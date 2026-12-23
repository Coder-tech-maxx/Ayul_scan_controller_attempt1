import csv
import json
import math
import os
import subprocess

CONTROLLER_BIN = "./controller"
SAVE_FILE = "saved_session.bin"


def start_controller():
    proc = subprocess.Popen(
        [CONTROLLER_BIN],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    while True:
        line = proc.stdout.readline().strip()
        if line == "READY":
            break
        print(" ", line)
    return proc


def send_command(proc, command, app_results, stats):
    proc.stdin.write(command + "\n")
    proc.stdin.flush()

    while True:
        line = proc.stdout.readline().strip()
        if line == "DONE":
            break
        if line.startswith("RESULT "):
            data = json.loads(line[len("RESULT "):])
            sid = data["session_id"]
            stats["attempts"] += 1
            if sid in app_results:
                print(f"  APP: Duplicate session {sid} ignored (already saved)")
            else:
                app_results[sid] = data
                print(f"  APP: Stored unique result for session {sid} ({len(data['points'])} points)")
        else:
            print(" ", line)


def print_electrical_check(point):
    # Sign convention: Z = R + jX (capacitive tissue has negative X)
    r = point["r_ohm"]
    x = point["x_ohm"]
    xc = -x
    z_mag = math.sqrt(r * r + x * x)
    phase_deg = math.degrees(math.atan2(x, r))
    conductance_s = r / (r * r + x * x)

    print("\n=== ELECTRICAL BENCH CHECK (Z = R + jX) ===")
    print(f"Sample       : {point['path']} @ {point['frequency_hz']} Hz")
    print(f"Raw R, X     : R = {r:.3f} ohm, X = {x:.3f} ohm")
    print(f"Capacitive Xc: {xc:.3f} ohm")
    print(f"Magnitude |Z|: {z_mag:.4f} ohm")
    print(f"Phase angle  : {phase_deg:.4f} deg (BIA magnitude: {abs(phase_deg):.4f} deg)")
    print(f"Conductance G: {conductance_s:.8f} S ({conductance_s * 1000:.4f} mS)")


def run_case(case_id, rows):
    print(f"\n================ CASE: {case_id} ================")

    # Reset simulated storage between cases
    if os.path.exists(SAVE_FILE):
        os.remove(SAVE_FILE)

    app_results = {}
    stats = {"attempts": 0}
    proc = start_controller()

    for row in rows:
        t_ms = int(float(row["t_ms"]))
        ev = row["event"].strip()
        sid = row["session_id"].strip() or "NONE"

        if ev == "POWER_CUT":
            print(f"  HARNESS {t_ms}: POWER_CUT (killing controller process)")
            proc.kill()
            proc.wait()
            proc = None
            continue

        if ev == "BOOT":
            print(f"  HARNESS {t_ms}: BOOT (restarting controller)")
            proc = start_controller()
            continue

        if proc is None:
            continue

        if ev == "START":
            cmd = f"START {t_ms} {sid} {row['device_id']} {row['firmware']} {row['calibration_id']} {row['synthetic']}"
        elif ev == "SENSORS":
            cmd = (
                f"SENSORS {t_ms} {sid} "
                f"{int(float(row['weight_g']))} {int(float(row['height_mm']))} "
                f"{int(float(row['stable']))} {int(float(row['contacts']))}"
            )
        elif ev == "POINT":
            cmd = (
                f"POINT {t_ms} {sid} {row['path']} {int(float(row['frequency_hz']))} "
                f"{row['r_ohm']} {row['x_ohm']} {row['quality']} {row['origin']}"
            )
        elif ev in ("STEP_OFF", "CANCEL", "ACK"):
            cmd = f"{ev} {t_ms} {sid}"
        elif ev in ("TICK", "LINK_UP"):
            cmd = f"{ev} {t_ms}"
        else:
            continue

        send_command(proc, cmd, app_results, stats)

    if proc is not None:
        proc.stdin.close()
        proc.wait()

    print(
        f"SUMMARY [{case_id}]: delivery_attempts={stats['attempts']}, "
        f"unique_app_results={len(app_results)}, sessions={list(app_results.keys())}"
    )
    return app_results


def main():
    cases = {}
    with open("events.csv", newline="") as f:
        for row in csv.DictReader(f):
            cid = row["case_id"].strip()
            cases.setdefault(cid, []).append(row)

    all_results = {}
    for cid, rows in cases.items():
        all_results[cid] = run_case(cid, rows)

    # Extra explicit CANCEL test (mid-scan + repeated cancel when already idle)
    cancel_rows = [
        {"t_ms": "0",   "event": "START",   "session_id": "X01", "device_id": "SIM-01", "firmware": "sim-1.0", "calibration_id": "SYN-CAL-01", "synthetic": "1"},
        {"t_ms": "200", "event": "SENSORS", "session_id": "X01", "weight_g": "70000", "height_mm": "1700", "stable": "1", "contacts": "8"},
        {"t_ms": "400", "event": "CANCEL",  "session_id": "X01"},
        {"t_ms": "500", "event": "CANCEL",  "session_id": "X01"},
    ]
    run_case("cancel_test", cancel_rows)

    # Save one complete session JSON to inspect and print the electrical bench check
    if "C01" in all_results.get("clean", {}):
        c01 = all_results["clean"]["C01"]
        with open("clean_C01_result.json", "w") as out:
            json.dump(c01, out, indent=2)
        sample = next(p for p in c01["points"] if p["path"] == "RA" and p["frequency_hz"] == 50000)
        print_electrical_check(sample)


if __name__ == "__main__":
    main()