"""how far one timed push of a GCS control moves the 22-inch copter.

For "one click = one step" on the GCS control pad (1 m sideways/forward,
1 m up/down, 15 degrees of turn): the step is a push of the stick at a fixed
strength for a fixed time, sent as MANUAL_CONTROL 10 times a second like the
app does. This measures the distance (or angle) each push gives in Loiter,
with the copter's own parameters (LOIT_ACC_MAX_M, LOIT_BRK_DELAY, ...), once
the copter has settled again, so the app's numbers come from measurement.

RC is cut first (SIM_RC_FAIL = 1) and the GCS flies, as in real use.

    python3 custom/tools/sitl/sc_rc_step_calibrate.py
"""

import math
import time

import sitl_common as c
import sim_22inch as s22
from pymavlink import mavutil
from sc_rc_failsafe import Remote, Gcs, Watch, Flight, sim_param, wait_for, read_param, now

INSTANCE = 17


class TickGcs(Gcs):
    """Gcs whose push is an exact number of its 10-a-second messages, like the app's."""

    def __init__(self, port):
        super().__init__(port)
        self.burst = None            # (sticks, messages left)

    def run(self):
        last_hb = 0
        while not self.stop_flag:
            t = now()
            if t - last_hb >= 1.0:
                self.send(self.conn.mav.heartbeat_send, mavutil.mavlink.MAV_TYPE_GCS,
                          mavutil.mavlink.MAV_AUTOPILOT_INVALID, 0, 0, 0)
                last_hb = t
            st = self.sticks
            b = self.burst
            if b is not None:
                st = b[0]
                self.burst = (b[0], b[1] - 1) if b[1] > 1 else None
            if st is not None:
                x, y, z, r = st
                self.send(self.conn.mav.manual_control_send, 1, int(x), int(y), int(z), int(r), 0)
                self.sent += 1
            time.sleep(0.1)


def settle(f, timeout=12):
    """Wait until the copter is still (speed and climb small) for 1 s."""
    t0 = now()
    still_since = None
    while now() - t0 < timeout:
        g = f.w.get("GLOBAL_POSITION_INT")
        moving = g is None or math.hypot(g.vx, g.vy) / 100.0 > 0.15 or abs(g.vz) / 100.0 > 0.15
        if moving:
            still_since = None
        elif still_since is None:
            still_since = now()
        elif now() - still_since >= 1.0:
            return True
        time.sleep(0.05)
    return False


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-step-calibrate", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    results = []
    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        m.mav.request_data_stream_send(m.target_system, m.target_component, mavutil.mavlink.MAV_DATA_STREAM_ALL, 10, 1)
        rev = {ch: int(read_param(m, "RC%d_REVERSED" % ch) or 0) for ch in (1, 2, 3, 4)}
        sx = -1 if rev[2] else 1
        sy = -1 if rev[1] else 1
        sr = -1 if rev[4] else 1
        if not r.take_off(40):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500
        w = Watch(m, "watch")
        w.start()
        gcs = TickGcs(r.ports["gcs_udp"])
        if not gcs.conn.wait_heartbeat(timeout=30):
            raise RuntimeError("no heartbeat through the relay")
        gcs.start()
        gw = Watch(gcs.conn, "gcs")
        gw.start()
        f = Flight(w)
        time.sleep(2)
        sim_param(r, w, "SIM_RC_FAIL", 1)
        wait_for(lambda: gw.mode() == "RTL", 10)
        gcs.sticks = (0, 0, 500, 0)
        time.sleep(1)
        r.check("GCS flies in Loiter", gcs.set_mode(gw, "LOITER") is not None, str(gw.mode()))
        settle(f, 20)

        def pulse(st, secs):
            # exactly round(secs * 10) messages, then neutral (gcs.sticks stays neutral)
            gcs.burst = (st, max(1, int(round(secs * 10))))
            while gcs.burst is not None:
                time.sleep(0.02)
            time.sleep(0.1)

        def horizontal(name, st, secs, axis):
            settle(f)
            p0, y0 = f.ned(), math.radians(f.yaw_deg())
            pulse(st, secs)
            settle(f)
            p1 = f.ned()
            dn, de = p1[0] - p0[0], p1[1] - p0[1]
            fwd = dn * math.cos(y0) + de * math.sin(y0)
            right = -dn * math.sin(y0) + de * math.cos(y0)
            d = fwd if axis == "fwd" else right
            results.append((name, secs, d))
            r.note("%-10s %.1f s -> %.2f m (off-axis %.2f m)" % (name, secs, d, right if axis == "fwd" else fwd))

        def vertical(name, st, secs):
            settle(f)
            a0 = f.alt()
            pulse(st, secs)
            settle(f)
            d = f.alt() - a0
            results.append((name, secs, d))
            r.note("%-10s %.1f s -> %.2f m" % (name, secs, d))

        def yaw_still(timeout=10):
            # the turn has stopped: yaw rate under 0.5 deg/s for 1 s
            t0, since = now(), None
            while now() - t0 < timeout:
                a = f.w.get("ATTITUDE")
                if a and abs(math.degrees(a.yawspeed)) < 0.5:
                    since = since or now()
                    if now() - since >= 1.0:
                        return True
                else:
                    since = None
                time.sleep(0.05)
            return False

        def turn(name, st, secs):
            settle(f)
            yaw_still()
            y0 = f.yaw_deg()
            pulse(st, secs)
            time.sleep(0.5)
            yaw_still()
            d = (f.yaw_deg() - y0 + 540) % 360 - 180
            results.append((name, secs, d))
            r.note("%-10s %.1f s -> %.1f deg" % (name, secs, d))

        import sys
        if "stab" in sys.argv[1:]:
            # Stabilize: how fast it climbs or sinks at each throttle, from
            # 40 m, 4 s each; Loiter brings it back up in between.
            for z in (500, 500, 575, 650, 725, 425):
                gcs.set_mode(gw, "LOITER")
                gcs.sticks = (0, 0, 750, 0)
                wait_for(lambda: f.alt() >= 40, 60)
                gcs.sticks = (0, 0, 500, 0)
                settle(f, 15)
                a0 = f.alt()
                gcs.sticks = (0, 0, z, 0)
                gcs.set_mode(gw, "STABILIZE")
                t0 = now()
                low = a0
                while now() - t0 < 4.0 and f.alt() > 12:
                    low = min(low, f.alt())
                    time.sleep(0.05)
                d = f.alt() - a0
                results.append(("stab%d" % z, now() - t0, d))
                r.note("stabilize z=%d (%+d %%): %.1f m in %.1f s (%.2f m/s)"
                       % (z, (z - 500) // 5, d, now() - t0, d / max(0.1, now() - t0)))
                gcs.sticks = (0, 0, 500, 0)
            gcs.set_mode(gw, "LOITER")
            raise StopIteration
        if "yaw1" in sys.argv[1:]:
            # The 1-degree click: short, weak pushes, both ways. A 0 % push
            # first shows how far the heading wanders with no input at all.
            for pct, n in ((0, 1), (10, 1), (12, 1), (15, 1), (10, 2)):
                r.note("== turn, stick %d %%, %d message(s)" % (pct, n))
                for _ in range(3):
                    turn("yaw%dx%d" % (pct, n), (0, 0, 500, sr * pct * 10), n / 10.0)
                if pct:
                    turn("yaw%dx%dL" % (pct, n), (0, 0, 500, -sr * pct * 10), n / 10.0)
            raise StopIteration
        only_yaw = "yaw" in sys.argv[1:]
        if only_yaw:
            r.note("== exact message counts: right 50 % x4, up/down 50 % x10, three each")
            for _ in range(3):
                horizontal("right50", (0, sy * 500, 500, 0), 0.4, "right")
                vertical("up50", (0, 0, 750, 0), 1.0)
                vertical("down50", (0, 0, 250, 0), 1.0)
            for pct, msgs in ((25, (2, 3, 4)), (15, (3, 4, 5, 6))):
                r.note("== turn right (yaw), stick %d %%, exact messages" % pct)
                for n in msgs:
                    for _ in range(3):
                        turn("yaw%d" % pct, (0, 0, 500, sr * pct * 10), n / 10.0)
            r.note("== turn left (yaw), stick 15 %, 5 messages")
            for _ in range(3):
                turn("yaw15L", (0, 0, 500, -sr * 150), 0.5)
        r.note("== right (roll), stick 50 %") if not only_yaw else None
        if only_yaw:
            raise StopIteration
        r.note("== right (roll), stick 50 %")
        for secs in (0.2, 0.3, 0.4, 0.5, 0.6, 0.8):
            horizontal("right50", (0, sy * 500, 500, 0), secs, "right")
        r.note("== forward (pitch), stick 50 %")
        for secs in (0.3, 0.4, 0.5):
            horizontal("fwd50", (sx * 500, 0, 500, 0), secs, "fwd")
        r.note("== up (throttle), stick 50 %")
        for secs in (0.4, 0.6, 0.8, 1.0, 1.2):
            vertical("up50", (0, 0, 750, 0), secs)
        r.note("== down (throttle), stick 50 %")
        for secs in (0.4, 0.6, 0.8, 1.0, 1.2):
            vertical("down50", (0, 0, 250, 0), secs)
        r.note("== turn right (yaw), stick 25 %")
        for secs in (0.1, 0.2, 0.3, 0.4):
            turn("yaw25", (0, 0, 500, sr * 250), secs)
        r.note("== repeat for spread: right 0.4 s x3, up 0.8 s x3, yaw 0.2 s x3")
        for _ in range(3):
            horizontal("right50", (0, sy * 500, 500, 0), 0.4, "right")
            vertical("up50", (0, 0, 750, 0), 0.8)
            turn("yaw25", (0, 0, 500, sr * 250), 0.2)
        r.check("measured", len(results) > 20, "%d pushes" % len(results))
        sim_param(r, w, "SIM_RC_FAIL", 0)
        gcs.sticks = None
        gcs.release()
        time.sleep(2)
        c.set_mode(m, "LAND")
        r.check("landed and disarmed", c.wait_armed(m, False, 180))
    except StopIteration:
        r.check("measured", len(results) >= 6, "%d pushes" % len(results))
        sim_param(r, w, "SIM_RC_FAIL", 0)
        gcs.sticks = None
        gcs.release()
        time.sleep(2)
        c.set_mode(m, "LAND")
        r.check("landed and disarmed", c.wait_armed(m, False, 180))
    except Exception as e:
        r.check("scenario ran to the end", False, repr(e))
    finally:
        remote.stop_flag = True
        verdict = r.write_log()
        r.stop()
    return verdict


if __name__ == "__main__":
    print(run())
