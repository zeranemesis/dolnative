"""Optional per-process Windows counters. No dependency on a vendor GPU SDK."""
import ctypes as ct
from ctypes import wintypes as wt
import os
import statistics
import time


class Memory(ct.Structure):
    _fields_ = [("size", wt.DWORD), ("faults", wt.DWORD), ("peak", ct.c_size_t),
                ("resident", ct.c_size_t), ("other", ct.c_size_t * 6)]


class Value(ct.Structure):
    _fields_ = [("status", wt.DWORD), ("value", ct.c_double)]


class Item(ct.Structure):
    _fields_ = [("name", wt.LPWSTR), ("data", Value)]


class Gpu:
    """Collect busiest engine and dedicated/shared memory, when exposed by WDDM."""
    def __init__(self, pid):
        self.pdh = ct.WinDLL("pdh")
        self.query = wt.HANDLE()
        self.prefix = f"pid_{pid}_"
        self.counters = {}
        self.samples = {}
        if self.pdh.PdhOpenQueryW(None, 0, ct.byref(self.query)):
            raise OSError("PDH query unavailable")
        paths = {"engine": r"\GPU Engine(*)\Utilization Percentage",
                 "dedicated": r"\GPU Process Memory(*)\Dedicated Usage",
                 "shared": r"\GPU Process Memory(*)\Shared Usage"}
        for name, path in paths.items():
            counter = wt.HANDLE()
            if not self.pdh.PdhAddEnglishCounterW(self.query, path, 0, ct.byref(counter)):
                self.counters[name] = counter

    def sample(self):
        if self.pdh.PdhCollectQueryData(self.query):
            return
        for name, counter in self.counters.items():
            size, count = wt.DWORD(), wt.DWORD()
            read = self.pdh.PdhGetFormattedCounterArrayW
            read(counter, 0x8200, ct.byref(size), ct.byref(count), None)
            if not size.value:
                continue
            buf = ct.create_string_buffer(size.value)
            if read(counter, 0x8200, ct.byref(size), ct.byref(count), buf):
                continue
            items = ct.cast(buf, ct.POINTER(Item))
            values = [items[i].data.value for i in range(count.value)
                      if items[i].data.status in (0, 1) and items[i].name.startswith(self.prefix)]
            if values:
                result = max(values) if name == "engine" else sum(values)
                self.samples.setdefault(name, []).append(result)

    def close(self):
        self.pdh.PdhCloseQuery(self.query)
        result = {}
        for name, values in self.samples.items():
            if name == "engine":
                result["gpu_busiest_engine_mean_pct"] = round(statistics.mean(values), 2)
                result["gpu_samples"] = len(values)
            else:
                result[f"gpu_{name}_peak_mib"] = round(max(values) / 2**20, 2)
        return result


def request_close(pid):
    # Target only the tested game's visible windows. Allow normal save/profile cleanup.
    user = ct.WinDLL("user32")
    callback = ct.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    user.IsWindowVisible.argtypes = [wt.HWND]
    user.GetWindowThreadProcessId.argtypes = [wt.HWND, ct.POINTER(wt.DWORD)]
    user.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]

    @callback
    def close(hwnd, unused):
        owner = wt.DWORD()
        user.GetWindowThreadProcessId(hwnd, ct.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            user.PostMessageW(hwnd, 0x10, 0, 0)
        return True

    user.EnumWindows(close, 0)


def monitor(process, seconds=None, ready_file=None):
    """Wait for a subprocess and return process-wide CPU seconds and peak working set."""
    if os.name != "nt":
        process.wait()
        return {}
    start = time.monotonic()
    timeout_start = start if ready_file is None else None
    kernel = ct.WinDLL("kernel32")
    kernel.OpenProcess.restype = wt.HANDLE
    handle = wt.HANDLE(kernel.OpenProcess(0x100410, False, process.pid))
    gpu = None
    stats = {}
    try:
        try:
            gpu = Gpu(process.pid)
        except (AttributeError, OSError):
            pass
        while process.poll() is None:
            now = time.monotonic()
            # With optional pipeline warmup the first frame can take longer
            # than the entire requested measurement. Still bound a failed start.
            if timeout_start is None and (ready_file.exists() or now - start >= 210):
                timeout_start = now
                stats["startup_seconds"] = round(now - start, 2)
            if seconds and timeout_start is not None and now - timeout_start >= seconds:
                request_close(process.pid)
            if gpu:
                gpu.sample()
            if handle:
                mem = Memory(size=ct.sizeof(Memory))
                if kernel.K32GetProcessMemoryInfo(handle, ct.byref(mem), mem.size):
                    stats["ram_peak_mib"] = round(mem.peak / 2**20, 2)
            if handle:
                kernel.WaitForSingleObject(handle, 1000)
            else:
                time.sleep(1)
        if handle:
            times = (ct.c_ulonglong * 4)()
            if kernel.GetProcessTimes(handle, *(ct.byref(times, 8*i) for i in range(4))):
                stats["cpu_seconds"] = round((times[2] + times[3]) / 1e7, 4)
    finally:
        if handle:
            kernel.CloseHandle(handle)
        if gpu:
            stats.update(gpu.close())
    return stats
