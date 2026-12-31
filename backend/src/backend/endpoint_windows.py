"""Create Windows discovery objects with a protected user-only DACL from the first handle."""
from contextlib import contextmanager
import ctypes as c
from ctypes import wintypes as w
import msvcrt
import os

_adv = c.WinDLL("advapi32", use_last_error=True)
_kernel = c.WinDLL("kernel32", use_last_error=True)
_kernel.CreateFileW.restype = w.HANDLE
_kernel.LocalFree.argtypes = [w.HLOCAL]
_kernel.CloseHandle.argtypes = [w.HANDLE]


class _Attributes(c.Structure):
    _fields_ = [("length", w.DWORD), ("descriptor", w.LPVOID), ("inherit", w.BOOL)]


def _require(ok):
    if not ok:
        raise c.WinError(c.get_last_error())


def _user_sid():
    # GetCurrentProcessToken pseudo-handle, TokenUser (SID_AND_ATTRIBUTES).
    token = w.HANDLE(-4)
    size = w.DWORD()
    _adv.GetTokenInformation(token, 1, None, 0, c.byref(size))
    data = c.create_string_buffer(size.value)
    _require(_adv.GetTokenInformation(token, 1, data, size, c.byref(size)))
    return _sid_string(w.LPVOID.from_buffer(data))


@contextmanager
def _attributes(*, inherit=False):
    sid = _user_sid()
    descriptor = w.LPVOID()
    flags = "OICI" if inherit else ""  # propagate only from the data home
    sddl = f"O:{sid}D:P(A;{flags};FA;;;{sid})"
    _require(_adv.ConvertStringSecurityDescriptorToSecurityDescriptorW(
        sddl, 1, c.byref(descriptor), None))
    try:
        yield c.byref(_Attributes(c.sizeof(_Attributes), descriptor, False))
    finally:
        _kernel.LocalFree(descriptor)


def mkdir(path, *, inherit=False):
    with _attributes(inherit=inherit) as attrs:
        if not _kernel.CreateDirectoryW(str(path), attrs) and c.get_last_error() != 183:  # already exists
            raise c.WinError(c.get_last_error())


def create(path):
    with _attributes() as attrs:
        # GENERIC_WRITE, FILE_SHARE_READ (for ACL inspection), CREATE_NEW
        handle = _kernel.CreateFileW(str(path), w.DWORD(0x40000000), 1, attrs, 1, 0x80, None)
        if handle == w.HANDLE(-1).value:
            raise c.WinError(c.get_last_error())
        try:
            return msvcrt.open_osfhandle(handle, os.O_WRONLY | os.O_BINARY)
        except OSError:
            _kernel.CloseHandle(handle)
            raise


def check(path, private, *, ancestor=False, inherit=False):
    """Check owner and actual access masks, including inherited grants on the home."""
    owner, acl, descriptor = w.LPVOID(), w.LPVOID(), w.LPVOID()
    # SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION
    result = _adv.GetNamedSecurityInfoW(str(path), 1, 5, c.byref(owner), None, c.byref(acl),
                                        None, c.byref(descriptor))
    if result:
        raise c.WinError(result)
    try:
        if private:
            control, revision = w.WORD(), w.DWORD()
            _require(_adv.GetSecurityDescriptorControl(descriptor, c.byref(control), c.byref(revision)))
            if not control.value & 0x1000:  # SE_DACL_PROTECTED
                raise PermissionError(f"Endpoint inherits permissions at {path}. Choose a private local --home.")
        _check_acl(path, owner, acl, private, ancestor, inherit)
    finally:
        _kernel.LocalFree(descriptor)


def _sid_string(ptr):
    value = w.LPWSTR()
    _require(_adv.ConvertSidToStringSidW(ptr, c.byref(value)))
    try:
        return value.value
    finally:
        _kernel.LocalFree(value)


def _check_acl(path, owner, acl, private, ancestor, inherit):
    sid = _user_sid()
    error = PermissionError(f"Unsafe permissions on {path}. Choose a private local --home.")
    trusted = {sid, "S-1-5-18", "S-1-5-32-544"}  # user, SYSTEM, local administrators
    if ancestor:
        # TrustedInstaller may own system directories.
        trusted.add("S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464")
    if not acl or _sid_string(owner) not in (trusted if ancestor else {sid}):
        raise error
    # CPython mkdir(0700) grants OWNER RIGHTS (OW) full control. It denotes
    # the owner verified above, never an independent principal. Private
    # discovery objects still require the literal user SID below.
    trusted.add("S-1-3-4")
    # ACL header: revision, reserved, size, ACE count, reserved.
    count = w.WORD.from_address(acl.value + 4).value
    if private and count != 1:
        raise error
    for index in range(count):
        ace = w.LPVOID()
        _require(_adv.GetAce(acl, index, c.byref(ace)))
        kind, flags = (c.c_ubyte * 2).from_address(ace.value)
        if not private and (kind == 1 or flags & 8):  # deny or inherit-only
            continue
        if kind != 0:
            raise error
        mask = w.DWORD.from_address(ace.value + 4).value
        trustee = _sid_string(w.LPVOID(ace.value + 8))
        if private:
            if trustee != sid or mask != 0x1F01FF or flags != (3 if inherit else 0):
                raise error
        elif trustee not in trusted:
            # Ancestors may allow sibling creation, but must prevent replacement
            # (delete, delete-child, write owner/DACL, or generic full control).
            forbidden = 0x100D0040 if ancestor else 0x500D0156
            if mask & forbidden:
                raise error
