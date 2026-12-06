#!/usr/bin/env python3
"""Intel Arc GPU clocks, through IGCL (ControlLib.dll) -- no extra install.

The governor reacts to idle time between frames (upstream measured A at 1636 MHz and B at
1157 on an Arc 140V), so a live A/B comparison has to know what clock each preset ran at.
IGCL is the driver's own control library and is already on Windows:

    python tools/gpu_clock.py              # one reading per frequency domain
    python tools/gpu_clock.py --watch 5    # sample for 5 s every 0.2 s, print the median
    python tools/gpu_clock.py --csv out.csv --watch 8

Fields and calls from Intel's igcl_api.h (drivers.gpu.control-library).
"""
import argparse
import ctypes as C
import sys
import time

DLL = "ControlLib.dll"
CTL_FREQ_DOMAIN_GPU = 0
DOMAINS = {0: "gpu", 1: "memory", 2: "media"}


class CtlApplicationId(C.Structure):
    _fields_ = [("Data1", C.c_uint32), ("Data2", C.c_uint16), ("Data3", C.c_uint16),
                ("Data4", C.c_uint8 * 8)]


class CtlInitArgs(C.Structure):
    _fields_ = [("Size", C.c_uint32),          # uint32_t
                ("Version", C.c_uint8),        # uint8_t, then three bytes of padding
                ("AppVersion", C.c_uint32),    # ctl_version_info_t is a uint32_t
                ("flags", C.c_uint32),
                ("SupportedVersion", C.c_uint32),
                ("ApplicationUID", CtlApplicationId)]


class CtlFreqProperties(C.Structure):
    _fields_ = [("Size", C.c_uint32), ("Version", C.c_uint8),
                ("type", C.c_int), ("canControl", C.c_bool),
                ("min", C.c_double), ("max", C.c_double)]


class CtlFreqState(C.Structure):
    _fields_ = [("Size", C.c_uint32), ("Version", C.c_uint8),
                ("currentVoltage", C.c_double), ("request", C.c_double),
                ("tdp", C.c_double), ("efficient", C.c_double), ("actual", C.c_double),
                ("throttleReasons", C.c_uint32)]


def lib():
    dll = C.WinDLL(DLL)
    dll.ctlInit.argtypes = [C.POINTER(CtlInitArgs), C.POINTER(C.c_void_p)]
    dll.ctlInit.restype = C.c_int
    dll.ctlEnumerateDevices.argtypes = [C.c_void_p, C.POINTER(C.c_uint32), C.POINTER(C.c_void_p)]
    dll.ctlEnumerateDevices.restype = C.c_int
    dll.ctlEnumFrequencyDomains.argtypes = [C.c_void_p, C.POINTER(C.c_uint32), C.POINTER(C.c_void_p)]
    dll.ctlEnumFrequencyDomains.restype = C.c_int
    dll.ctlFrequencyGetProperties.argtypes = [C.c_void_p, C.POINTER(CtlFreqProperties)]
    dll.ctlFrequencyGetProperties.restype = C.c_int
    dll.ctlFrequencyGetState.argtypes = [C.c_void_p, C.POINTER(CtlFreqState)]
    dll.ctlFrequencyGetState.restype = C.c_int
    return dll


def open_domains(dll):
    args = CtlInitArgs()
    args.Size = C.sizeof(CtlInitArgs)
    args.Version = 0
    args.AppVersion = (1 << 16) | 1          # CTL_MAKE_VERSION(1, 1), the header shipped here
    args.flags = 0
    api = C.c_void_p()
    rc = dll.ctlInit(C.byref(args), C.byref(api))
    if rc != 0:
        raise SystemExit("ctlInit -> 0x%08X" % (rc & 0xFFFFFFFF))
    count = C.c_uint32(0)
    rc = dll.ctlEnumerateDevices(api, C.byref(count), None)
    if rc != 0 or count.value == 0:
        raise SystemExit("ctlEnumerateDevices -> 0x%08X, %d device(s)" % (rc & 0xFFFFFFFF, count.value))
    devices = (C.c_void_p * count.value)()
    rc = dll.ctlEnumerateDevices(api, C.byref(count), devices)
    if rc != 0:
        raise SystemExit("ctlEnumerateDevices(fill) -> 0x%08X" % (rc & 0xFFFFFFFF))
    domains = []
    for device in devices:
        n = C.c_uint32(0)
        rc = dll.ctlEnumFrequencyDomains(device, C.byref(n), None)
        if rc != 0 or n.value == 0:
            continue
        handles = (C.c_void_p * n.value)()
        rc = dll.ctlEnumFrequencyDomains(device, C.byref(n), handles)
        if rc != 0:
            continue
        for handle in handles:
            props = CtlFreqProperties()
            props.Size = C.sizeof(CtlFreqProperties)
            props.Version = 0
            if dll.ctlFrequencyGetProperties(handle, C.byref(props)) != 0:
                continue
            domains.append((handle, props))
    return domains


def read(dll, handle):
    state = CtlFreqState()
    state.Size = C.sizeof(CtlFreqState)
    state.Version = 0
    if dll.ctlFrequencyGetState(handle, C.byref(state)) != 0:
        return None
    return state


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--watch", type=float, default=0.0, help="sample for this many seconds")
    ap.add_argument("--interval", type=float, default=0.25)
    ap.add_argument("--csv", default=None)
    ap.add_argument("--domain", default="gpu")
    args = ap.parse_args()

    dll = lib()
    domains = open_domains(dll)
    if not domains:
        print("no frequency domains")
        return 1
    picked = [(h, p) for h, p in domains if DOMAINS.get(p.type) == args.domain] or domains

    if args.watch <= 0:
        for handle, props in picked:
            state = read(dll, handle)
            if state is None:
                print("%-6s (state unavailable)" % DOMAINS.get(props.type, props.type))
                continue
            print("%-6s actual %7.0f MHz  request %7.0f  tdp %7.0f  min %5.0f max %5.0f  throttle 0x%X"
                  % (DOMAINS.get(props.type, props.type), state.actual, state.request, state.tdp,
                     props.min, props.max, state.throttleReasons))
        return 0

    out = open(args.csv, "w") if args.csv else None
    if out:
        out.write("t_s,actual_mhz,request_mhz,tdp_mhz,throttle\n")
    started = time.perf_counter()
    samples = []
    while time.perf_counter() - started < args.watch:
        handle, _props = picked[0]
        state = read(dll, handle)
        if state is not None:
            t = time.perf_counter() - started
            samples.append(state.actual)
            if out:
                out.write("%.3f,%.0f,%.0f,%.0f,0x%X\n" % (t, state.actual, state.request, state.tdp, state.throttleReasons))
        time.sleep(args.interval)
    if out:
        out.close()
    if not samples:
        print("no samples")
        return 1
    ordered = sorted(samples)
    median = ordered[len(ordered) // 2]
    print("gpu clock: median %.0f MHz, min %.0f, max %.0f, %d samples over %.1f s"
          % (median, ordered[0], ordered[-1], len(samples), args.watch))
    return 0


if __name__ == "__main__":
    sys.exit(main())
