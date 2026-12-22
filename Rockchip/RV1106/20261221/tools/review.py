"""Review the archived R1 timing, IQ and capture logs using only Python 3."""
import csv
import hashlib
import statistics
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
IQ = ROOT / "iq/sc235hgs_ZC-XT01_default.json"


def check(ok, message):
    if not ok:
        raise ValueError(message)


def review_timing():
    driver = (ROOT / "sysdrv/source/kernel/drivers/media/i2c/sc235hgs.c").read_text(encoding="utf-8")

    def constant(name):
        return int(re.search(r"^#define\s+SC235HGS_" + name + r"\s+(\d+)", driver, re.M)[1])

    rate = constant("LINE_RATE")
    margin = constant("EXPOSURE_MARGIN")
    hts = constant("HTS")
    pixels = constant("LINE_PIXELS")
    lane_rate = pixels * rate * constant("BITS_PER_SAMPLE") // constant("LANES")
    check("data_rate_mbps " + str(lane_rate // 1000000) in
          (ROOT / "evidence/driver-check.log").read_text(encoding="utf-8"),
          "DPHY and pixel rate disagree")
    iq = json.loads(IQ.read_bytes())
    sensor = iq["sensor_calib"]
    height = sensor["resolution"]["height"]
    check(sensor["CISTimeSet"]["Linear"]["CISLinTimeRegMaxFac"]["fCoeff"] == [1, margin],
          "IQ and driver exposure margins disagree")
    state = (ROOT / "evidence/final60.state").read_text(encoding="utf-8")
    regs = dict(re.findall(r"^([0-9a-f]{4}): ([0-9a-f ]+)$", state, re.M))
    width = sensor["resolution"]["width"]
    words = bytes.fromhex(regs["3208"])
    check([int.from_bytes(words[i:i+2], "big") for i in range(0, len(words), 2)]
          == [width, height, hts, rate // 60], "Window or timing readback mismatch")
    check(regs["301f"] == "6d" and regs["4837"] == "13", "Expected XT01 0x6D")
    # Reproduce mains_period_lines() for a sensor with a 60 fps maximum.
    min_blank = rate // 60 - height
    period = ((height + min_blank) * 3 + 2) // 5
    shutter = (int(regs["3e00"].replace(" ", ""), 16) >> 4) & 0xffff
    check(shutter == period == rate // 100, "10 ms readback mismatch")
    print(f"Driver: {rate} lines/s, {1e6 / rate:.3f} us/line, margin={margin}")
    print(f"HTS={hts}, HBLANK={pixels-width}, lane={lane_rate/1e6:g} Mbps, 10 ms={period} lines")
    for fps in (20, 30, 60):
        vts = rate // fps
        print(f"{fps} fps: VTS={vts}, VBLANK={vts-height}, max={vts-margin} lines "
              f"({1000 * (vts-margin) / rate:.3f} ms)")
    for sub in iq["main_scene"][0]["sub_scene"]:
        scene = sub["scene_isp32"]
        init = scene["ae_calib"]["LinearAeCtrl"]["InitExp"]
        lsc = scene["lsc_v2"]["common"]["enable"]
        mode = scene["wb_v32"]["control"]["mode"]
        print(f"{sub['name']}: init={init['InitTimeValue'] * rate:g} lines, "
              f"gain={init['InitGainValue']}x, AWB={mode}, LSC={lsc}")
    return rate, sensor["Gain2Reg"]["GainRange"][2], margin, period


def review_log(name, expected_runs):
    data = (ROOT / "evidence" / name).read_text(encoding="utf-8")
    rows, runs, size = [], 0, None
    for line in data.splitlines():
        if line.startswith("1600x1200 "):
            fmt = line.split()[1]
            size = {"NV12": 1600 * 1200 * 3 // 2, "BG10": 2048 * 1200}[fmt]
            check(f"size={size} " in line, line)
        elif line.startswith("frame="):
            row = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
            check(row["bytes"] == size and row["seq"] == row["frame"] - 1
                  and row["gaps"] == row["errors"] == 0, line)
            rows.append(row)
        elif line.startswith("frames="):
            summary = dict(re.findall(r"(\w+)=([\d.]+)", line))
            n = int(summary["frames"])
            check(rows and rows[0]["frame"] == 1 and rows[-1]["frame"] == n, line)
            elapsed = rows[-1]["ts_us"] - rows[0]["ts_us"]
            check(elapsed > 0, line)
            fps = (n - 1) * 1e6 / elapsed
            check(f"{fps:.3f}" == summary["fps"] and summary["gaps"] == summary["errors"] == "0", line)
            print(f"{name} {fmt}: {n} frames, {n-1} intervals in {elapsed} us -> {fps:.3f} fps")
            size = None
            runs += 1
            rows.clear()
    check(runs == expected_runs and not rows, f"Incomplete log: {name}")
    return data


def review_long_test():
    folder = ROOT / "long-test"
    with (folder / "samples.csv").open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    active = [r for r in rows if r["phase"] == "capture"]
    end = float(active[-1]["uptime_s"])
    temps = [int(r["soc_mC"]) / 1000 for r in active]
    tail = [t for t, r in zip(temps, active) if float(r["uptime_s"]) > end - 600]
    previous = [t for t, r in zip(temps, active) if end - 1200 < float(r["uptime_s"]) <= end - 600]
    for key in ("isp_err", "loss", "cif_err"):
        check(max(int(r[key]) for r in active if r[key]) == 0, key)
    summary = (folder / "capture-summary.log").read_text(encoding="utf-8")
    check("frames=486124 fps=60.000" in summary and "reason=deadline rc=0" in summary
          and "gaps=0 errors=0" in summary.split("frames=486124")[-1], "Long capture")
    avg = statistics.mean(tail)
    print(f"Thermal: {len(temps)} points, peak {max(temps):.1f} C, "
          f"last 10 min {avg:.1f} C, change {avg-statistics.mean(previous):+.2f} C")
    lines = (folder / "cpu.log").read_text(encoding="utf-8").splitlines()
    cpu = [list(map(int, line.split()[1:9])) for line in lines if line.startswith("cpu ")]
    proc = [sum(map(int, line.split()[13:15])) for line in lines if "(r1-capture)" in line]
    total = sum(cpu[1]) - sum(cpu[0])
    busy = total - (cpu[1][3] - cpu[0][3])
    print(f"CPU: system {busy/total:.2%}, process {(proc[1]-proc[0])/total:.2%}")


if __name__ == "__main__":
    for line in (ROOT / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
        digest, path = line.split("  ", 1)
        check(hashlib.sha256((ROOT / path).read_bytes()).hexdigest() == digest, path)
    print("Archive SHA256 OK")
    rate, unity, margin, period = review_timing()
    review_log("raw-summary.log", 4)
    review_log("isp-default.log", 1)
    review_log("A960.log", 1)
    review_log("B864.log", 1)
    modes = review_log("final-modes.log", 10)
    check(re.findall(r"^10ms=(\d+) lines$", modes, re.M) == [str(period)] * 3,
          "RAW AE period mismatch")
    manual = re.findall(r"interval=1/(\d+) s\nexposure=(\d+) gain32=\d+ auto=0", modes)
    check([(int(fps), int(exp)) for fps, exp in manual[:3]] ==
          [(fps, rate // fps - margin) for fps in (60, 30, 20)], "RAW exposure limit mismatch")
    log = review_log("final60.log", 1)
    lines, gain = map(int, re.findall(r"AIQ frame=\d+ exp=(\d+) gain32=(\d+)", log)[-1])
    print(f"Final AIQ: {1000 * lines / rate:g} ms, gain request={gain / unity:g}x")
    review_long_test()
