"""Open a meshcore_py connection to a companion, with one retry (#2938).

On Windows a BLE connect sometimes fails during setup with OSError WinError -2147023673,
"The operation was canceled by the user" (bleak 2, seen inside start_notify), or with
BleakError("disconnected") (bleak 3). They are the same event: bleak's WinRT backend
documents that Windows cancels pending GATT operations when the link drops, and bleak 3
re-raises that cancel as BleakError("disconnected") when the link is down. Why the link
drops is not established; a retry a little later has always worked. So a connect is
tried twice, the second after a pause, and a retry is always reported, never silent.

Guide: docs/diagnostics/companion-drive.md
"""
import asyncio
import logging
import sys

RETRY_WAIT_S = 20.0

# meshcore_py logs raw SELF_INFO / DEVICE_INFO at DEBUG: the PIN, the node's position and
# its public key. Hold its loggers at WARNING whatever logging a caller configures.
for _name in ("meshcore", "bleak"):
    logging.getLogger(_name).setLevel(logging.WARNING)


def retryable_errors():
    """The connect errors worth one retry: OSError, plus bleak's BleakError when bleak is present."""
    try:
        from bleak.exc import BleakError
    except ImportError:
        return (OSError,)
    return (OSError, BleakError)


async def connect(kind, target, retries=1, wait_s=RETRY_WAIT_S, factory=None, log=None, retry_on=None):
    """A connected MeshCore, or None. kind is "ble" or "serial".

    factory(kind, target) is the coroutine that opens one connection; tests pass a fake.
    retry_on is the tuple of exception types worth a retry; anything else propagates.
    """
    if kind not in ("ble", "serial"):
        raise ValueError("kind must be 'ble' or 'serial', got %r" % (kind,))
    factory = factory or _open
    log = log or (lambda msg: print(msg, file=sys.stderr, flush=True))
    retry_on = retry_on or retryable_errors()
    for attempt in range(retries + 1):
        try:
            mc = await factory(kind, target)
            if mc is not None:
                if attempt:
                    log("connected on retry %d" % attempt)
                return mc
            reason = "no response from the companion"
        except retry_on as e:
            reason = "%s: %s" % (type(e).__name__, e)
        if attempt < retries:
            log("connect attempt %d failed (%s); retrying in %.0f s" % (attempt + 1, reason, wait_s))
            await asyncio.sleep(wait_s)
        else:
            log("connect failed after %d attempt(s) (%s)" % (attempt + 1, reason))
    return None


async def _open(kind, target):
    from meshcore import MeshCore

    if kind == "ble":
        return await MeshCore.create_ble(target, default_timeout=15)
    return await MeshCore.create_serial(target, 115200, default_timeout=15)
