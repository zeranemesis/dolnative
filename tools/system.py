"""What Windows and Linux do differently, for the other tools: imported, it also gives Linux the names of the player's
folders (LOCALAPPDATA, APPDATA), as runtime/host.c does for a game started alone."""
import ctypes
import os
import shutil

WINDOWS = os.name == "nt"
EXE = "dolnative.exe" if WINDOWS else "dolnative"
BACKEND = "d3d12" if WINDOWS else "vulkan"  # the graphics interface when none is asked for (runtime/natives_vi.c)
if WINDOWS:
    import msvcrt
else:
    import fcntl
    home = os.environ.get("XDG_DATA_HOME", "")
    home = home if os.path.isabs(home) else os.path.expanduser("~/.local/share")
    for name in ("LOCALAPPDATA", "APPDATA"):
        if not os.environ.get(name):
            os.environ[name] = home
            os.makedirs(home, exist_ok=True)


def lock(f):
    """This open file for one process at a time, till unlock() or its end. OSError: another one has it."""
    if WINDOWS:
        f.seek(0)
        msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
    else:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)


def unlock(f):
    if WINDOWS:
        f.seek(0)
        msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
    else:
        fcntl.flock(f, fcntl.LOCK_UN)


def memory():
    """The computer's, in bytes."""
    if not WINDOWS:
        return os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES")
    state = (ctypes.c_uint64 * 8)(64)  # MEMORYSTATUSEX: its size first, then the whole memory
    ctypes.windll.kernel32.GlobalMemoryStatusEx(state)
    return state[1]


def on_disk(path):
    """What a file takes: less than its size when it has holes."""
    if not WINDOWS:
        s = os.stat(path)
        return min(s.st_size, s.st_blocks * 512)
    high = ctypes.c_ulong()
    call = ctypes.windll.kernel32.GetCompressedFileSizeW
    call.restype = ctypes.c_ulong
    low = call(ctypes.c_wchar_p(os.path.abspath(path)), ctypes.byref(high))
    return os.path.getsize(path) if low == 0xFFFFFFFF and not high.value else high.value << 32 | low


def allow_holes(f):
    """The parts of this file never written will take no room: said to Windows only, and refused by a disk that is not
    NTFS (the holes are then plain zeros)."""
    if WINDOWS:  # FSCTL_SET_SPARSE
        ctypes.windll.kernel32.DeviceIoControl(ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno())), 0x900C4, None, 0,
                                               None, 0, ctypes.byref(ctypes.c_ulong()), None)


def language():
    """The two letters of the system's language."""
    if WINDOWS:
        return {0x0C: "fr", 0x09: "en", 0x07: "de", 0x0A: "es", 0x10: "it", 0x13: "nl"}.get(
            ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3FF, "en")
    return next(filter(None, map(os.environ.get, ("LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"))), "en")[:2]


def seven_zip():
    """The path of 7-Zip, None without it."""
    for name in ("7z", "7zz", "7za"):
        if found := shutil.which(name):
            return found
    usual = os.path.join(os.environ.get("ProgramFiles", ""), "7-Zip", "7z.exe")
    return usual if WINDOWS and os.path.exists(usual) else None


def clang():
    """Linux: (clang, clang++) to compile the games with, the newest numbered one ("clang-18") without the plain name;
    None when it or lld is missing."""
    for end in ("", *(f"-{n}" for n in range(30, 15, -1))):
        found = shutil.which("clang" + end), shutil.which("clang++" + end)
        if all(found) and (shutil.which("ld.lld" + end) or shutil.which("ld.lld")):
            return found
    return None
