"""Phase 2, step 7: the GCS failsafe's remaining paths in the real app.

SITL with the 22-inch copter's own parameters; this script plays the remote
and the simulator, and runs the app's RcFailsafeSitlTest in its "paths"
scenario (custom/tests/RcFailsafeSitlTest.cpp), which plays the pilot:
"Let the failsafe continue", then "Fly from the GCS" from the banner; the
remote's mode switch while the GCS flies (keep control, then hand over);
"Give back to the failsafe"; and landing with the GCS controls only. The
test prints "SITLTEST <step>" lines; this script answers them:

    READY         -> cut the remote (SIM_RC_FAIL = 1)
    SWITCH_RTL    -> the remote back (first time), then its mode switch
                     (channel 7, FLTMODE_CH) to position 6 = RTL
    SWITCH_LOITER -> its mode switch to position 4 = Loiter
    CUT_AGAIN     -> cut the remote again

    python3 custom/tools/sitl/sc_rc_paths.py
"""

import os
import subprocess
import tempfile
import threading
import time

import sitl_common as c
import sim_22inch as s22
from sc_rc_failsafe import Remote, CH_MODE, PWM_LOITER, PWM_RTL

INSTANCE = 13


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-paths", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    proc = None
    m = None
    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500
        time.sleep(10)
        r.check("Loiter before the test", c.set_mode(m, "LOITER"))

        home = tempfile.mkdtemp(prefix="skywin-paths-", dir=r.work)
        env = dict(os.environ)
        for k in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            d = os.path.join(home, k.lower())
            os.makedirs(d, exist_ok=True)
            env[k] = d
        env["QT_QPA_PLATFORM"] = "offscreen"
        env["SKYWIN_SITL_SCENARIO"] = "paths"
        env["SKYWIN_SITL_GCS_PORT"] = str(r.ports["gcs_udp"])
        env["SKYWIN_SITL_RELAY_PORT"] = str(r.ports["relay_udp"])
        r.note("app test: RcFailsafeSitlTest, paths (GCS UDP %d <-> relay %d)"
               % (r.ports["gcs_udp"], r.ports["relay_udp"]))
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

        state = {}
        handled = 0                      # steps repeat (GPS_OFF twice): answer each in order
        deadline = time.time() + 900
        while proc.poll() is None and time.time() < deadline:
            while handled < len(steps):
                step = steps[handled]
                handled += 1
                r.note("app says %s" % step)
                if step == "READY":
                    c.param_set(m, "SIM_RC_FAIL", 1)
                elif step == "SWITCH_RTL":
                    if not state.get("rc_back"):
                        c.param_set(m, "SIM_RC_FAIL", 0)
                        state["rc_back"] = True
                        time.sleep(2)          # the remote is back; nothing moved yet
                    remote.ch[CH_MODE] = PWM_RTL
                elif step == "SWITCH_LOITER":
                    remote.ch[CH_MODE] = PWM_LOITER
                elif step == "CUT_AGAIN":
                    c.param_set(m, "SIM_RC_FAIL", 1)
                    state["rc_back"] = False
            time.sleep(0.2)
        if proc.poll() is None:
            os.killpg(proc.pid, 9)
            r.check("app test finished in time", False)
        t.join(5)
        for line in out_lines:
            if line.startswith(("PASS", "FAIL", "Totals", "   Loc", "   Actual", "   Expected", "SITLTEST")) \
                    or "QINFO" in line and ("RcFailsafeSitlTest" in line or "rcfailsafe" in line):
                r.note("app: " + line[:300])
        totals = [l for l in out_lines if l.startswith("Totals:")]
        r.check("app test passed", proc.returncode == 0 and totals and " 0 failed" in totals[-1]
                and " 4 skipped" in totals[-1], totals[-1] if totals else "no totals (exit %s)" % proc.returncode)
        r.check("every step reached", "DONE" in steps, str(steps))

        c.param_set(m, "SIM_RC_FAIL", 0)
        remote.ch[CH_MODE] = PWM_LOITER
        time.sleep(2)
        if c.wait_armed(m, False, 2):
            r.check("landed and disarmed by the GCS controls", True)
        else:
            c.set_mode(m, "LAND")
            r.check("landed and disarmed", c.wait_armed(m, False, 180))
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
