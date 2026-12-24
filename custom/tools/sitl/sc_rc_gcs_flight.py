"""A whole flight from the GCS in the real app.

SITL with the 22-inch copter's own parameters, except the five settings a GCS
flight needs (GCS_FLIGHT below). The remote is on with its throttle at the
bottom the whole time. The app's RcFailsafeSitlTest plays the pilot: neutral
controls on the ground, take-off to 10 m, forward, an 8 s link cut in which
the copter must start its own failsafe and not obey the low throttle, taking
it back, and landing.

    ARM           -> arm it in Stabilize
    BLACKOUT_LONG -> nothing either way for 8 s

    python3 custom/tools/sitl/sc_rc_gcs_flight.py
"""

import os
import subprocess
import tempfile
import threading
import time

import sitl_common as c
import sim_22inch as s22
from pymavlink import mavutil
from sc_rc_failsafe import Remote

INSTANCE = 19

GCS_FLIGHT = {"FS_GCS_ENABLE": 1, "FS_OPTIONS": 0, "FS_GCS_TIMEOUT": 3, "RC_OVERRIDE_TIME": 4,
              "RC9_OPTION": 46}


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    params.update(GCS_FLIGHT)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-gcs-flight", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    proc = None
    m = None
    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        remote.ch[8] = 2000                # the GCS cut-off switch: controls allowed
        r.note("pre-arm healthy: %s" % c.wait_ekf_ready(m, 120))
        r.check("Stabilize before the test", c.set_mode(m, "STABILIZE"))

        home = tempfile.mkdtemp(prefix="skywin-gcsflight-", dir=r.work)
        env = dict(os.environ)
        for k in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            d = os.path.join(home, k.lower())
            os.makedirs(d, exist_ok=True)
            env[k] = d
        env["QT_QPA_PLATFORM"] = "offscreen"
        env["SKYWIN_SITL_SCENARIO"] = "gcsflight"
        env["SKYWIN_SITL_GCS_PORT"] = str(r.ports["gcs_udp"])
        env["SKYWIN_SITL_RELAY_PORT"] = str(r.ports["relay_udp"])
        r.note("app test: RcFailsafeSitlTest, gcsflight (GCS UDP %d <-> relay %d)"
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

        handled = 0                      # steps repeat (GPS_OFF twice): answer each in order
        deadline = time.time() + 900
        while proc.poll() is None and time.time() < deadline:
            while handled < len(steps):
                step = steps[handled]
                handled += 1
                r.note("app says %s" % step)
                if step == "ARM":
                    for _ in range(10):
                        if c.command(m, mavutil.mavlink.MAV_CMD_COMPONENT_ARM_DISARM, 1) == 0:
                            break
                        r.note("arm refused: %s" % c.statustexts(m, 2)[-2:])
                        time.sleep(1)
                elif step == "BLACKOUT_LONG":
                    r.relay.blackout = True
                    time.sleep(8)
                    r.relay.blackout = False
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
                and " 7 skipped" in totals[-1], totals[-1] if totals else "no totals (exit %s)" % proc.returncode)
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
