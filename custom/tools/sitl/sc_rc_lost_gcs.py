"""Phase 2, step 2: the real GCS app sees RC loss and does not take over by itself.

The 22-inch copter in SITL (its own parameters) and the Skywin GCS built in
build/Debug (offscreen, throw-away data folder). The remote is cut with
SIM_RC_FAIL = 1 and brought back with 0.

Checks:
- the GCS records rc_lost (RcFailsafeController saw the RC health bit go);
- nobody answers the dialog: the copter keeps flying its own failsafe (RTL)
  and the GCS never switches it to Loiter (it only asks);
- RC back: the GCS records rc_restored (the remote has control).

    python3 custom/tools/sitl/sc_rc_lost_gcs.py
"""

import sys
import time

import sitl_common as c
import sim_22inch as s22

INSTANCE = 9


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-lost-gcs", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    try:
        r.start_sitl()
        r.start_gcs()
        r.wait_gcs_connected()
        m = r.mav
        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        # Fly away from home so RTL has somewhere to go.
        m.mav.set_position_target_local_ned_send(0, 1, 1, c.mavutil.mavlink.MAV_FRAME_LOCAL_NED,
                                                 0b110111111000, 80, 0, -30, 0, 0, 0, 0, 0, 0, 0, 0)
        time.sleep(20)
        r.check("Loiter before the loss", c.set_mode(m, "LOITER"))

        r.note("RC cut (SIM_RC_FAIL = 1)")
        c.param_set(m, "SIM_RC_FAIL", 1)
        rows = r.wait_rows("SELECT * FROM session_events WHERE event = 'rc_lost'", timeout=15)
        r.check("GCS records rc_lost", rows, rows and rows[-1]["detail"])

        # Nobody answers: 20 s later the copter is still flying its own failsafe.
        # Drop the messages queued on the control link while waiting above, so
        # the modes below are the copter's current ones, in order.
        while m.recv_match(blocking=False) is not None:
            pass
        modes = []
        t0 = time.time()
        while time.time() - t0 < 20:
            modes.append(c.current_mode(m))
            time.sleep(1)
        r.note("modes while the dialog waits, in order: %s" % modes)
        r.check("the GCS does not take over by itself (no Loiter while RC is lost)",
                "LOITER" not in modes and "RTL" in modes, str(sorted(set(x for x in modes if x))))
        ev = [e["event"] for e in r.q("SELECT event FROM session_events ORDER BY id")]
        r.check("no rc_gcs_control without the pilot", "rc_gcs_control" not in ev, str(ev))

        r.note("RC back (SIM_RC_FAIL = 0)")
        c.param_set(m, "SIM_RC_FAIL", 0)
        rows = r.wait_rows("SELECT * FROM session_events WHERE event = 'rc_restored'", timeout=15)
        r.check("GCS records rc_restored", rows, rows and rows[-1]["detail"])

        r.end_flight()
    except Exception as e:
        r.check("scenario ran to the end", False, repr(e))
    finally:
        r.kill_gcs()
        verdict = r.write_log()
        r.stop()
    return verdict


if __name__ == "__main__":
    print(run())
