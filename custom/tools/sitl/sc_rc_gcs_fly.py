"""Phase 2, steps 3 and 5: the real app flies the copter from the GCS after RC loss.

SITL with the 22-inch copter's own parameters; this script plays the remote
(SITL's RC input) and the simulator, and runs the app's RcFailsafeSitlTest
(custom/tests/RcFailsafeSitlTest.cpp), which plays the pilot: it confirms
"Fly from the GCS", flies forward/right/turn/up with the controller's sticks,
then hands back to the remote. The test prints "SITLTEST <step>" lines; this
script answers them:

    READY        -> cut the remote (SIM_RC_FAIL = 1)
    RC_BACK_LOW  -> remote throttle at the bottom, RC back, then a switch flipped
    THROTTLE_MID -> remote throttle to the middle
    THROTTLE_LOW -> remote throttle to the bottom (step 5: after a passing stick check)

    python3 custom/tools/sitl/sc_rc_gcs_fly.py
"""

import os
import subprocess
import sys
import tempfile
import threading
import time

import sitl_common as c
import sim_22inch as s22
from sc_rc_failsafe import Remote

INSTANCE = 10


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-gcs-fly", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    proc = None
    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500
        m.mav.set_position_target_local_ned_send(0, 1, 1, c.mavutil.mavlink.MAV_FRAME_LOCAL_NED,
                                                 0b110111111000, 60, 0, -30, 0, 0, 0, 0, 0, 0, 0, 0)
        time.sleep(15)
        r.check("Loiter before the test", c.set_mode(m, "LOITER"))

        home = tempfile.mkdtemp(prefix="skywin-gcs-fly-", dir=r.work)
        env = dict(os.environ)
        for k in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            d = os.path.join(home, k.lower())
            os.makedirs(d, exist_ok=True)
            env[k] = d
        env["QT_QPA_PLATFORM"] = "offscreen"
        env["SKYWIN_SITL_SCENARIO"] = "fly"
        env["SKYWIN_SITL_GCS_PORT"] = str(r.ports["gcs_udp"])
        env["SKYWIN_SITL_RELAY_PORT"] = str(r.ports["relay_udp"])
        r.note("app test: RcFailsafeSitlTest (GCS UDP %d <-> relay %d)" % (r.ports["gcs_udp"], r.ports["relay_udp"]))
        proc = subprocess.Popen([c.GCS_BIN, "--allow-multiple", "--unittest:RcFailsafeSitlTest"], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
                                start_new_session=True)
        out_lines = []
        steps = []

        def reader():
            for line in proc.stdout:
                out_lines.append(line.rstrip("\n"))
                if line.startswith("SITLTEST "):
                    steps.append(line.split(None, 1)[1].strip())
        t = threading.Thread(target=reader, daemon=True)
        t.start()

        handled = 0                      # steps repeat (THROTTLE_MID twice): answer each in order
        deadline = time.time() + 900
        while proc.poll() is None and time.time() < deadline:
            while handled < len(steps):
                step = steps[handled]
                handled += 1
                r.note("app says %s" % step)
                if step == "READY":
                    c.param_set(m, "SIM_RC_FAIL", 1)
                elif step == "RC_BACK_LOW":
                    remote.ch[2] = 1000
                    time.sleep(0.5)
                    c.param_set(m, "SIM_RC_FAIL", 0)
                    time.sleep(3)              # RC back, nothing moved: the GCS cannot know yet
                    remote.ch[5] = 1900        # the remote's pilot flips a switch (channel 6) to ask
                elif step == "THROTTLE_MID":
                    remote.ch[2] = 1500
                elif step == "THROTTLE_LOW":
                    remote.ch[2] = 1000
            time.sleep(0.2)
        if proc.poll() is None:
            os.killpg(proc.pid, 9)
            r.check("app test finished in time", False)
        t.join(5)
        for line in out_lines:
            if line.startswith(("PASS", "FAIL", "Totals", "   Loc", "   Actual", "   Expected", "SITLTEST")) \
                    or "QINFO" in line and "RcFailsafeSitlTest" in line:
                r.note("app: " + line[:300])
        totals = [l for l in out_lines if l.startswith("Totals:")]
        r.check("app test passed", proc.returncode == 0 and totals and " 0 failed" in totals[-1]
                and " 4 skipped" in totals[-1], totals[-1] if totals else "no totals (exit %s)" % proc.returncode)
        r.check("every step reached", "DONE" in steps, str(steps))

        c.set_mode(m, "LAND")
        r.check("landed and disarmed", c.wait_armed(m, False, 180))
    except Exception as e:
        r.check("scenario ran to the end", False, repr(e))
    finally:
        if proc and proc.poll() is None:
            os.killpg(proc.pid, 9)
        remote.stop_flag = True
        verdict = r.write_log()
        r.stop()
    return verdict


if __name__ == "__main__":
    print(run())
