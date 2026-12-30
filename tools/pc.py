"""What this PC lends to a program: its processors and its memory."""
import ctypes
import os


def processors():
    """Those this process may run on: on Windows os.process_cpu_count() counts them all, even for one held to two cores."""
    kernel = ctypes.WinDLL("kernel32")
    kernel.GetCurrentProcess.restype = ctypes.c_void_p
    kernel.GetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_size_t)]
    ours, whole = ctypes.c_size_t(), ctypes.c_size_t()
    kernel.GetProcessAffinityMask(kernel.GetCurrentProcess(), ctypes.byref(ours), ctypes.byref(whole))
    if ours.value == whole.value:  # all of them (0 and 0 for more than 64)
        return os.cpu_count() or 1
    return ours.value.bit_count()


def memory():
    """(bytes of memory, bytes of it still free)"""
    status = (ctypes.c_uint64 * 8)(64)  # MEMORYSTATUSEX: its size first
    ctypes.windll.kernel32.GlobalMemoryStatusEx(status)
    return status[1], status[2]


def link_jobs(cores, memory):
    """How many threads finish the code of a game at its link: one per 2 GB, but two from two cores on, whatever the memory (the
    second one takes 60 MB more for Mario Sunshine, and the link half the time)."""
    return max(1, min(cores, max(2, memory >> 31)))
