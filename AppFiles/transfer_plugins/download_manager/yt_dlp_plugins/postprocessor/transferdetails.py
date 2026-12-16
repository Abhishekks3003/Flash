"""Report response-body bytes read by the native yt-dlp downloader."""
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from collections import deque
from email.utils import parsedate_to_datetime
import re
import itertools
import os
from yt_dlp.networking import Request
import sys
import threading
import time

from yt_dlp.postprocessor.common import PostProcessor


class _DownloadPacer:
    """One budget for all HTTP, fragment and byte-range readers in this job."""
    def __init__(self):
        self.view = None
        self.lock = threading.Lock()
        self.debt = 0
        self.last = time.monotonic()
        if os.name != 'nt':
            return
        try:
            import ctypes
            from ctypes import wintypes
            kernel = ctypes.WinDLL('kernel32')
            kernel.OpenFileMappingW.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)
            kernel.OpenFileMappingW.restype = wintypes.HANDLE
            kernel.MapViewOfFile.argtypes = (wintypes.HANDLE, wintypes.DWORD, wintypes.DWORD,
                                             wintypes.DWORD, ctypes.c_size_t)
            kernel.MapViewOfFile.restype = ctypes.c_void_p
            kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
            # Read-only, per-process mapping. The view lasts for this one download.
            handle = kernel.OpenFileMappingW(4, False, f'Local\\DownloadManagerRate_{os.getpid()}')
            if handle:
                try:
                    address = kernel.MapViewOfFile(handle, 4, 0, 0, 4)
                    if address:
                        self.view = ctypes.c_long.from_address(address)
                finally:
                    kernel.CloseHandle(handle)
        except (ImportError, OSError, AttributeError):
            pass

    def consume(self, count):
        if not count or self.view is None or not self.view.value:
            return
        with self.lock:
            self.debt += count
            while True:
                cap = self.view.value
                if cap <= 0:
                    self.debt = 0
                    return
                now = time.monotonic()
                self.debt = max(0, self.debt - (now - self.last) * cap)
                self.last = now
                wait = self.debt / cap - 0.06
                if wait <= 0:
                    return
                time.sleep(min(wait, 0.05))


class _Slice:
    """Half-open media range. The coordinator may shorten its end under sample_lock."""
    def __init__(self, first, end):
        self.pos = self.mark = first
        self.end = end
        self.checked = time.monotonic()
        self.slow = self.speed = 0
        self.split = self.reopen = self.replaced = False

    def sample(self, now, peer, limited):
        elapsed = now - self.checked
        if elapsed < .5 or self.replaced:
            return
        self.speed = (self.pos - self.mark) / elapsed
        self.checked, self.mark = now, self.pos
        if limited or elapsed > 2 or peer < 65536 or self.speed * 4 >= peer:
            self.slow = 0
        else:
            self.slow += elapsed
        if self.slow >= 3 and self.end - self.pos >= 65536:
            self.reopen = self.replaced = True


class TransferDetailsPP(PostProcessor):
    def __init__(self, downloader=None, ceiling=32):
        super().__init__(downloader)
        self.ceiling = max(1, min(32, int(ceiling)))

    def run(self, info):
        downloader = self._downloader
        if getattr(downloader, "_dm_tracks_requests", False):
            return [], info
        original_open = downloader.urlopen
        pacer = _DownloadPacer()
        sequence = itertools.count(1)
        output_lock = threading.Lock()
        # Count the output of each stream once. Fragment progress can be
        # cumulative across concurrent workers and is not a reliable file size.
        streams = info.get('requested_formats') or [info]
        # The native fragment downloader owns concurrency for HLS/DASH. Do not
        # start another pool inside each fragment request.
        fragmented = any(
            s.get('fragments') or 'm3u8' in (s.get('protocol') or '')
            or 'dash' in (s.get('protocol') or '') for s in streams)
        lengths = []
        estimates = []
        for stream in streams:
            exact = stream.get('filesize')
            size = exact or stream.get('filesize_approx')
            if not size and stream.get('tbr') and info.get('duration'):
                size = stream['tbr'] * 125 * info['duration']
            lengths.append(int(size or 0))
            estimates.append(not exact)
        files = {}
        completed = set()
        last_report = 0

        def progress(event):
            nonlocal last_report
            if not last_report and sys.stdout:
                sys.stdout.flush()  # Finish writing the resume snapshot before a pause.
            status = event.get('status')
            filename = event.get('filename')
            if not filename or status not in ('downloading', 'finished'):
                return
            if status != 'finished' and time.monotonic() - last_report < 0.2:
                return
            with output_lock:
                now = time.monotonic()
                if status != 'finished' and now - last_report < 0.2:
                    return
                index = files.get(filename, (len(files), 0))[0]
                if index >= len(lengths) or filename in completed:
                    return
                path = filename if status == 'finished' else event.get('tmpfilename') or filename + '.part'
                try:
                    with open(path, 'rb') as part:
                        saved = os.fstat(part.fileno()).st_size
                except (OSError, TypeError):
                    return
                last_report = now
                files[filename] = (index, saved)
                if status == 'finished':
                    completed.add(filename)
                    lengths[index], estimates[index] = saved, False
                elif event.get('total_bytes') and not event.get('fragment_count'):
                    lengths[index], estimates[index] = int(event['total_bytes']), False
                received = sum(entry[1] for entry in files.values())
                total = sum(lengths) if all(lengths) else -1
                if total < received:
                    total = -1
                finished = len(completed) == len(lengths)
                print(f"DMSTAT {received} {total} {int(any(estimates))} {int(finished)}",
                      file=sys.stderr, flush=True)

        downloader.add_progress_hook(progress)

        def tracked_response(response):

            ident = next(sequence)
            length = response.headers.get("Content-Length", "")
            assigned = int(length) if length.isdecimal() else -1
            received = 0
            last = time.monotonic()
            ended = False
            reading = False
            closed = False
            original_read, original_close = response.read, response.close

            def emit(state):
                with output_lock:
                    print(f"DMCONN {ident} {received} {state} {assigned}", file=sys.stderr, flush=True)

            def finish(state):
                nonlocal ended
                if not ended:
                    ended = True
                    if state == "Closed" and received and assigned == received:
                        state = "Finished"
                    emit(state)

            def read(*args, **kwargs):
                nonlocal received, last, reading
                reading = True
                try:
                    block = original_read(*args, **kwargs)
                except Exception:
                    finish("Interrupted")
                    raise
                finally:
                    reading = False
                received += len(block)
                pacer.consume(len(block))
                now = time.monotonic()
                if not block or closed:
                    finish("Finished")
                elif now - last >= 0.25:
                    emit("Receiving")
                    last = now
                return block

            def close():
                nonlocal closed
                closed = True
                if not reading:
                    finish("Closed")
                return original_close()

            response.read, response.close = read, close
            emit("Receiving")
            return response

        def tracked_open(request):
            response = original_open(request)
            if fragmented or self.ceiling == 1:
                return tracked_response(response)
            headers = response.headers
            length = headers.get("Content-Length", "")
            validator = headers.get("ETag", "")
            validator_name = "ETag"
            if not validator.startswith('"'):
                try:
                    modified = headers["Last-Modified"]
                    age = parsedate_to_datetime(headers["Date"]) - parsedate_to_datetime(modified)
                    validator = modified if age.total_seconds() >= 60 else ""
                except (KeyError, TypeError, ValueError, OverflowError):
                    validator = ""
                validator_name = "Last-Modified"
            if (not validator or not length.isdecimal() or int(length) < 2097152
                    or headers.get("Content-Encoding", "identity") != "identity"
                    or headers.get("Accept-Ranges", "").lower() == "none"
                    or not headers.get("Content-Type", "").startswith(("video/", "audio/", "application/octet-stream"))):
                return tracked_response(response)
            start, size = 0, int(length)
            whole = size
            if response.status == 206:
                match = re.fullmatch(r"bytes (\d+)-(\d+)/(\d+)", headers.get("Content-Range", ""))
                if not match:
                    return tracked_response(response)
                start, end, whole = map(int, match.groups())
                if end-start+1 != size:
                    return tracked_response(response)
            elif response.status != 200:
                return tracked_response(response)

            template = Request(request) if isinstance(request, str) else request
            workers = min(self.ceiling, max(2, size // (2 << 20)))
            pool = ThreadPoolExecutor(max_workers=workers)
            original_read, original_close = response.read, response.close
            # The first bytes come from the response already opened by yt-dlp.
            # Queue subsequent slices ahead of consumption, in output order.
            prefix = min(size // 8, 512 * 1024)
            prefix_read = 0
            sample_seconds = 0.0
            cursor = start + prefix
            scheduled = cursor
            futures = deque()
            maximum = min(8 << 20, (32 << 20) // workers)
            initial = min(maximum, 1 << 20, max(256 << 10, size // (workers * 3)))
            chunks = [initial] * workers
            rates = [0.0] * workers
            measured_at = [0.0] * workers
            running = {}
            # Bound queued payload to 64 MiB and grow only after measured gains.
            limit = min(4, workers)
            sample_lock = threading.Lock()
            sampled = time.monotonic()
            delivered = baseline = hold = slow = 0
            previous_limit = step = 0
            pending = bytearray()
            fallback = None
            closed = False

            def segment(piece):
                nonlocal delivered
                started = time.monotonic()
                result = bytearray()
                while not closed:
                    with sample_lock:
                        first, last = piece.pos, piece.end - 1
                        piece.reopen = False
                    if first > last:
                        break
                    req = template.copy()
                    req.headers.update({"Range": f"bytes={first}-{last}", "If-Range": validator,
                                        "Accept-Encoding": "identity"})
                    with original_open(req) as part:
                        if (part.status != 206 or part.headers.get(validator_name) != validator
                                or part.headers.get("Content-Encoding", "identity") != "identity"
                                or part.headers.get("Content-Range") != f"bytes {first}-{last}/{whole}"):
                            raise ValueError("Server declined byte range")
                        tracked_response(part)
                        while not closed:
                            with sample_lock:
                                count = min(65536, piece.end - piece.pos)
                                if piece.reopen or not count:
                                    break
                            block = part.read(count)
                            if not block:
                                raise OSError("Incomplete media range")
                            with sample_lock:
                                # An in-flight read may cross the new boundary.
                                take = min(len(block), piece.end - piece.pos)
                                result.extend(block[:take])
                                piece.pos += take
                                delivered += take
                return result, len(result) / max(.016, time.monotonic() - started)

            def fill_queue():
                nonlocal scheduled, sampled, delivered, limit, baseline, hold, slow, previous_limit, step
                now = time.monotonic()
                for lane, stamp in enumerate(measured_at):
                    if now - stamp > 10:
                        rates[lane] = 0
                        chunks[lane] = initial
                for future, (lane, _) in list(running.items()):
                    if not future.done():
                        continue
                    if future.exception() is not None:
                        # The ordered reader resumes from the original response.
                        return
                    _, speed = future.result()
                    rates[lane] = .65 * rates[lane] + .35 * speed if rates[lane] else speed
                    measured_at[lane] = now
                    del running[future]
                if now - sampled >= .6:
                    with sample_lock:
                        rate = delivered / (now - sampled)
                        delivered = 0
                    sampled = now
                    if previous_limit and rate < baseline * 1.05:
                        step = (limit - previous_limit + 1) // 2
                        limit = previous_limit
                        hold, slow, baseline, previous_limit = 4, 0, 0, 0
                    elif baseline and rate < baseline * .70:
                        slow += 1
                        if slow >= 2:
                            limit = max(1, limit - 1)
                            hold, slow, baseline = 2, 0, rate
                    elif rate:
                        if previous_limit:
                            step = 0 if rate >= baseline * 1.25 else (limit - previous_limit + 1) // 2
                        slow, baseline, previous_limit = 0, rate, 0
                        if hold:
                            hold -= 1
                        elif limit < workers:
                            previous_limit = limit
                            limit = min(workers, limit + (step or limit))
                budget = limit - int(prefix_read < prefix)
                free = set(range(workers)).difference(lane for lane, _ in running.values())
                fastest = max(rates)
                limited = pacer.view is not None and pacer.view.value > 0
                with sample_lock:
                    for lane, piece in running.values():
                        peer = max((r for k, r in enumerate(rates)
                                    if k != lane and now - measured_at[k] < 5), default=0)
                        piece.sample(now, peer, limited)
                # Insert the new future immediately after its shortened
                # predecessor. Keep at most one extra slot for a blocked head.
                if not limited and free and len(running) < budget and len(futures) <= 2 * workers:
                    lane = max(free, key=rates.__getitem__)
                    for index, donor in enumerate(futures):
                        if donor not in running:
                            continue
                        piece = running[donor][1]
                        with sample_lock:
                            remaining = piece.end - piece.pos
                            if (piece.split or piece.replaced or piece.slow < 1 or remaining < 384 << 10
                                    or rates[lane] <= max(65535, 2 * piece.speed)):
                                continue
                            keep = max(128 << 10, int(remaining * piece.speed / (piece.speed + rates[lane])))
                            tail = _Slice(piece.pos + keep, piece.end)
                            piece.end, piece.split = tail.pos, True
                        future = pool.submit(segment, tail)
                        running[future] = lane, tail
                        futures.insert(index + 1, future)
                        free.remove(lane)
                        break
                while len(running) < budget and len(futures) < 2 * workers and scheduled < start + size:
                    lane = max(free, key=rates.__getitem__)
                    free.remove(lane)
                    if rates[lane]:
                        target = int(rates[lane] * min(1., maximum / fastest))
                        chunks[lane] = max(128 << 10, chunks[lane] // 2,
                                           min(target, chunks[lane] * 2))
                    end = min(scheduled + chunks[lane], start + size)
                    piece = _Slice(scheduled, end)
                    future = pool.submit(segment, piece)
                    running[future] = lane, piece
                    futures.append(future)
                    scheduled = end

            def read(amount=None):
                nonlocal cursor, fallback, prefix_read, pending, sample_seconds, sampled, baseline, previous_limit
                if fallback:
                    return fallback(amount) if amount is not None else fallback()
                unlimited = amount is None or amount < 0
                if amount == 0:
                    return b""
                if prefix_read < prefix:
                    before = time.monotonic()
                    first = original_read(prefix - prefix_read if unlimited else min(amount, prefix - prefix_read))
                    sample_seconds += time.monotonic() - before
                    if not first:
                        raise OSError("Incomplete initial media response")
                    prefix_read += len(first)
                    pacer.consume(len(first))
                    if prefix_read == prefix:
                        with output_lock:
                            print(f"DMCONN {next(sequence)} {prefix} Finished {prefix}", file=sys.stderr, flush=True)
                        baseline = prefix / max(.001, sample_seconds)
                        if size - prefix < baseline or (pacer.view is not None and pacer.view.value > 0):
                            # Reuse a quick or deliberately limited response.
                            pool.shutdown(wait=False)
                            response.read, response.close = original_read, original_close
                            fallback = tracked_response(response).read
                        else:
                            sampled, previous_limit = time.monotonic(), 1
                            fill_queue()
                    if not unlimited:
                        return first
                    return first + read()
                target = size if unlimited else amount
                while cursor < start + size and (not pending or unlimited):
                    # Refill on any completion, even if an earlier range is slow.
                    fill_queue()
                    while not futures[0].done():
                        done, _ = wait(running, timeout=.5, return_when=FIRST_COMPLETED)
                        if any(f.exception() is not None for f in done):
                            break
                        fill_queue()
                    future = futures.popleft()
                    try:
                        block, _ = future.result()
                    except Exception:
                        for queued in futures:
                            queued.cancel()
                        pool.shutdown(wait=True)
                        futures.clear()
                        skip = cursor - start - prefix_read - len(pending)
                        while skip:
                            block = original_read(min(skip, 65536))
                            if not block:
                                raise OSError("Incomplete fallback response")
                            pacer.consume(len(block))
                            skip -= len(block)
                        pending.clear()
                        response.read = original_read
                        response.close = original_close
                        fallback = tracked_response(response).read
                        return fallback(amount) if amount is not None else fallback()
                    if pending:
                        pending.extend(block)
                    else:
                        pending = block
                    cursor += len(block)
                    fill_queue()
                data = bytes(memoryview(pending)[:target])
                del pending[:target]
                return data

            def close():
                nonlocal closed
                if not closed:
                    closed = True
                    pool.shutdown(wait=True, cancel_futures=True)
                    original_close()

            response.read, response.close = read, close
            return response

        downloader.urlopen = tracked_open
        downloader._dm_tracks_requests = True
        return [], info




