"""every GCS-failsafe SITL scenario, one after the other.

Runs each script below on its own SITL instance (the 22-inch copter's own
parameters) and prints one line per scenario, then the total. Each writes its
own run log in custom/tools/sitl/runs/. All but the first drive the real app
(build/Debug/PreflightQGroundControl), so build it first.

    python3 custom/tools/sitl/run_rc_failsafe_suite.py            # all
    python3 custom/tools/sitl/run_rc_failsafe_suite.py link paths # some (by name)

About 25 minutes for all seven.
"""

import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))

SCENARIOS = [
    ("proof", "sc_rc_failsafe.py", "ArduCopter takes the GCS controls during its RC failsafe"),
    ("lost", "sc_rc_lost_gcs.py", "RC lost: the GCS asks, never takes over by itself; RC back"),
    ("fly", "sc_rc_gcs_fly.py", "flying from the GCS; the remote asks; the throttle check; the watch; the hand-over"),
    ("limited", "sc_rc_limited.py", "GPS lost: AltHold by itself, height held, GPS back to Loiter"),
    ("gcsflight", "sc_rc_gcs_flight.py", "a whole flight from the GCS, with a link cut"),
    ("limited-stabilize", "sc_rc_limited.py stabilize", "the same with Stabilize chosen"),
    ("link", "sc_rc_link.py", "slow and lossy link, 0.8 s / 2 s / 7 s cuts, the GCS link lost"),
    ("paths", "sc_rc_paths.py", "let the failsafe continue, the mode switch, give back, land with the GCS"),
    ("adverse", "sc_rc_adverse.py", "slow link + bad GPS + RC cut: limited mode, landed with the GCS"),
    ("land", "sc_rc_land.py", "flying from the GCS, land at a point picked on the map (Guided, then LAND)"),
    ("mission", "sc_rc_mission.py", "RC lost during a mission: continue it, then back to the failsafe's RTL"),
]


def main(names):
    chosen = [s for s in SCENARIOS if not names or s[0] in names]
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
    results = []
    for name, script, what in chosen:
        t0 = time.time()
        proc = subprocess.run([sys.executable] + script.split(), cwd=HERE, env=env, capture_output=True, text=True,
                              timeout=1800)
        lines = [l for l in proc.stdout.splitlines() if l.strip()]
        verdict = lines[-1].strip() if lines else "no output"
        fails = [l.strip() for l in proc.stdout.splitlines() if "FAIL" in l and "PASS" not in l][:3]
        results.append((name, verdict, time.time() - t0, what, fails))
        print("%-8s %-5s %4.0f s  %s" % (name, verdict, time.time() - t0, what), flush=True)
        for f in fails:
            print("         " + f[:200], flush=True)
    passed = sum(1 for r in results if r[1] == "PASS")
    print("%d of %d scenarios passed" % (passed, len(results)))
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
