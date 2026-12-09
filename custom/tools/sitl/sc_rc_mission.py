"""RC lost during a mission, in the real app.

SITL with the 22-inch copter's own parameters and flat simulated ground. A
400 m square at 30 m is loaded on the copter, which takes off and flies it in
AUTO. This script plays the remote and runs the app's RcFailsafeSitlTest in
its "mission" scenario (custom/tests/RcFailsafeSitlTest.cpp), which plays the
pilot: when the remote is cut the copter's failsafe takes it out of the
mission (RTL), "Continue the mission" puts it back in AUTO and it carries on
without the remote, then "Let the failsafe continue" brings RTL back.

    READY         -> cut the remote (SIM_RC_FAIL = 1)

    python3 custom/tools/sitl/sc_rc_mission.py
"""

import math
import os
import subprocess
import tempfile
import threading
import time

import sitl_common as c
import sim_22inch as s22
from sc_rc_failsafe import Remote, CH_MODE, PWM_LOITER

INSTANCE = 18
HOME = {"seq": 0, "current": 0, "frame": 0, "command": 16, "p": [0.0] * 4,
        "lat": 9.0481706, "lon": 38.8186616, "alt": 2632.2, "auto": 1}


def square_mission(side_m=400.0, alt=30.0):
    """Home, take-off, the four corners of a square to the north-east, RTL."""
    items = [HOME, dict(HOME, seq=1, frame=3, command=22, lat=0.0, lon=0.0, alt=alt)]
    for north, east in ((side_m, 0), (side_m, side_m), (0, side_m), (0, 0)):
        items.append(dict(HOME, seq=len(items), frame=3, alt=alt,
                          lat=HOME["lat"] + north / 111194.93,
                          lon=HOME["lon"] + east / (111194.93 * math.cos(math.radians(HOME["lat"])))))
    items.append(dict(HOME, seq=len(items), frame=3, command=20, lat=0.0, lon=0.0, alt=0.0))
    return items


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    params["SIM_TERRAIN"] = 0       # the hill north of home is higher than 30 m
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-mission", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    proc = None
    m = None
    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        r.check("mission on the copter", s22.ensure_mission(r, m, square_mission()))
        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500
        r.check("flying the mission", c.set_mode(m, "AUTO"))

        home = tempfile.mkdtemp(prefix="skywin-mission-", dir=r.work)
        env = dict(os.environ)
        for k in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            d = os.path.join(home, k.lower())
            os.makedirs(d, exist_ok=True)
            env[k] = d
        env["QT_QPA_PLATFORM"] = "offscreen"
        env["SKYWIN_SITL_SCENARIO"] = "mission"
        env["SKYWIN_SITL_GCS_PORT"] = str(r.ports["gcs_udp"])
        env["SKYWIN_SITL_RELAY_PORT"] = str(r.ports["relay_udp"])
        r.note("app test: RcFailsafeSitlTest, mission (GCS UDP %d <-> relay %d)"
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

        handled = 0
        deadline = time.time() + 900
        while proc.poll() is None and time.time() < deadline:
            while handled < len(steps):
                step = steps[handled]
                handled += 1
                r.note("app says %s" % step)
                if step == "READY":
                    c.param_set(m, "SIM_RC_FAIL", 1)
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
                and " 6 skipped" in totals[-1], totals[-1] if totals else "no totals (exit %s)" % proc.returncode)
        r.check("every step reached", "DONE" in steps, str(steps))

        c.param_set(m, "SIM_RC_FAIL", 0)
        remote.ch[CH_MODE] = PWM_LOITER
        time.sleep(2)
        c.set_mode(m, "LAND")
        r.check("landed and disarmed", c.wait_armed(m, False, 240))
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
