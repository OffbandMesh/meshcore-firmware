"""Host tests for pio-flash.py's PowerShell port listing (PS_ENUMERATE, #2356).

Run standalone:  python scripts/test_pio_flash_enumerate.py
Windows only (needs powershell.exe); skips elsewhere. No hardware: the two
PnP cmdlets are replaced by PowerShell functions of the same name, which take
precedence over cmdlets, so the real script runs against fixed fake ports.
"""
import importlib.util
import json
import shutil
import subprocess
import sys
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "pio_flash", Path(__file__).parent / "pio-flash.py"
)
pf = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pf)

FAILURES = []


def check(name, cond, detail=""):
    if cond:
        print(f"  PASS {name}")
    else:
        print(f"  FAIL {name} {detail}")
        FAILURES.append(name)


# Two ports: a composite native-USB board whose PARENT carries the serial, and
# a CP2102 whose OWN instance id carries it (parent is a hub port path).
FAKE_PORTS = r"""
function Get-PnpDevice {
    param($Class, [switch]$PresentOnly)
    @(
        [pscustomobject]@{ Status='OK'; FriendlyName='USB Serial Device (COM20)';
            DeviceID='USB\VID_303A&PID_1001&MI_00\9&1F2E3D4C&0&0000';
            InstanceId='USB\VID_303A&PID_1001&MI_00\9&1F2E3D4C&0&0000' },
        [pscustomobject]@{ Status='OK'; FriendlyName='Silicon Labs CP210x (COM7)';
            DeviceID='USB\VID_10C4&PID_EA60\0001A2B3';
            InstanceId='USB\VID_10C4&PID_EA60\0001A2B3' }
    )
}
$script:parentOf = @{
    'USB\VID_303A&PID_1001&MI_00\9&1F2E3D4C&0&0000' = 'USB\VID_303A&PID_1001\0123456789AB';
    'USB\VID_10C4&PID_EA60\0001A2B3' = 'USB\ROOT_HUB30\4&1A2B3C4D&0&0';
}
$script:calls = @()
"""

# Batch mode A: the batched call answers for every port.
BATCH_OK = r"""
function Get-PnpDeviceProperty {
    param([string[]]$InstanceId, $KeyName, $ErrorAction)
    $script:calls += ,$InstanceId.Count
    foreach ($i in $InstanceId) { [pscustomobject]@{ InstanceId=$i; Data=$script:parentOf[$i] } }
}
"""

# Batch mode B: any call with more than one id throws; single lookups work.
BATCH_THROWS = r"""
function Get-PnpDeviceProperty {
    param([string[]]$InstanceId, $KeyName, $ErrorAction)
    $script:calls += ,$InstanceId.Count
    if ($InstanceId.Count -gt 1) { throw 'batch failed' }
    [pscustomobject]@{ InstanceId=$InstanceId[0]; Data=$script:parentOf[$InstanceId[0]] }
}
"""

# Batch mode C: the batch answers for the native board only; the CP2102 is
# missing from the result. Only the missing port gets its own lookup.
BATCH_PARTIAL = r"""
function Get-PnpDeviceProperty {
    param([string[]]$InstanceId, $KeyName, $ErrorAction)
    $script:calls += ,$InstanceId.Count
    foreach ($i in $InstanceId) {
        if ($InstanceId.Count -gt 1 -and $i -like '*10C4*') { continue }
        [pscustomobject]@{ InstanceId=$i; Data=$script:parentOf[$i] }
    }
}
"""

TAIL = r"""
[Console]::Error.WriteLine('CALLS=' + ($script:calls -join ','))
"""


def run(mock):
    script = FAKE_PORTS + mock + pf.PS_ENUMERATE + TAIL
    r = subprocess.run(
        ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
        capture_output=True, text=True, timeout=60,
    )
    ports = {}
    for line in r.stdout.splitlines():
        line = line.strip()
        if line.startswith("{"):
            d = json.loads(line)
            ports[d["com"]] = d
    calls = ""
    for line in r.stderr.splitlines():
        if line.startswith("CALLS="):
            calls = line[len("CALLS="):]
    return r.returncode, ports, calls


def main():
    if shutil.which("powershell.exe") is None:
        print("SKIP: powershell.exe not available")
        return 0

    print("batched lookup answers for every port")
    rc, ports, calls = run(BATCH_OK)
    check("exit 0", rc == 0, f"rc={rc}")
    check("both ports listed", set(ports) == {"COM20", "COM7"}, str(set(ports)))
    check("native board serial from its parent",
          ports.get("COM20", {}).get("usb_serial") == "0123456789AB",
          str(ports.get("COM20")))
    check("CP2102 serial from its own id (parent is a hub path)",
          ports.get("COM7", {}).get("usb_serial") == "0001A2B3",
          str(ports.get("COM7")))
    check("one batched call, no per-port calls", calls == "2", f"calls={calls}")

    print("batched lookup throws: per-port fallback")
    rc, ports, calls = run(BATCH_THROWS)
    check("exit 0", rc == 0, f"rc={rc}")
    check("native board serial still found",
          ports.get("COM20", {}).get("usb_serial") == "0123456789AB",
          str(ports.get("COM20")))
    check("CP2102 serial still found",
          ports.get("COM7", {}).get("usb_serial") == "0001A2B3",
          str(ports.get("COM7")))
    check("batch tried once, then one call per port", calls == "2,1,1", f"calls={calls}")

    print("batched lookup misses one port: only that port falls back")
    rc, ports, calls = run(BATCH_PARTIAL)
    check("exit 0", rc == 0, f"rc={rc}")
    check("native board serial from the batch",
          ports.get("COM20", {}).get("usb_serial") == "0123456789AB",
          str(ports.get("COM20")))
    check("CP2102 serial after its own lookup",
          ports.get("COM7", {}).get("usb_serial") == "0001A2B3",
          str(ports.get("COM7")))
    check("batch once, then one call for the missing port", calls == "2,1", f"calls={calls}")

    print(f"{len(FAILURES)} failure(s)")
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
