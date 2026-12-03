"""Phase 2, step 1: can the GCS fly the copter when its RC is lost?

The 22-inch copter in ArduPilot's simulator, with its own parameters
(custom/tools/22Inches.params: RC failsafe = RTL after 1 s, GCS controls
accepted from system 255 for 3 s after the last one, no GCS failsafe).

Three connections:
- the "remote": SITL's RC input (UDP 5501 + 10 × instance), 16 channels at 50 Hz;
  RC loss is SIM_RC_FAIL = 1 (no pulses, as an ExpressLRS receiver set to
  "no pulses" does);
- the "GCS": system 255 through the link relay (which can delay, drop or black
  out the link, like the P900), sending MANUAL_CONTROL 10 times a second;
- the watcher: the control port, which sees what the copter really does and
  sets the simulator's own parameters (SIM_*). Nothing here touches a real
  aircraft.

What it answers (each a PASS/FAIL line in the run log, with the times measured):
 1. RC loss is seen by the GCS (SYS_STATUS RC health, the failsafe message, RTL).
 2. GCS controls during the RC failsafe: does the failsafe clear, and does a
    mode change to Loiter hold?
 3. Pitch, roll, yaw and throttle work; letting go stops and holds in Loiter.
 4. With 0.5 s delay and 10 % loss each way the controls still work.
 5. GCS link lost while flying from the GCS: back to the copter's own failsafe.
 6. RC returns while the GCS is flying, the remote's throttle at the bottom:
    who wins, and does the GCS see the remote's real stick positions?
 7. The remote's mode switch while the GCS is flying.
 8. Hand-over: how long until the remote flies (stop sending; release).
 9. Unreliable GPS: what the copter does, and whether AltHold flown from the
    GCS holds height.

    python3 custom/tools/sitl/sc_rc_failsafe.py
"""

import math
import os
import socket
import struct
import sys
import threading
import time

from pymavlink import mavutil

import sitl_common as c
import sim_22inch as s22

INSTANCE = 8
SYSID_GCS = 255
MANUAL_HZ = 10

# Mode switch on channel 7 (FLTMODE_CH = 7): positions 4 = Loiter, 6 = RTL.
CH_MODE = 6            # index 6 = channel 7
PWM_LOITER = 1555
PWM_RTL = 1800


def now():
    return time.time()


class Watch(threading.Thread):
    """Keeps the latest message of each type from the copter (system 1, component 1)."""

    def __init__(self, conn, name):
        super().__init__(daemon=True)
        self.conn, self.name = conn, name
        self.last = {}
        self.texts = []
        self.lock = threading.Lock()
        self.stop_flag = False

    def run(self):
        while not self.stop_flag:
            try:
                msg = self.conn.recv_match(blocking=True, timeout=0.5)
            except Exception:
                continue
            if msg is None or msg.get_type() == "BAD_DATA":
                continue
            if msg.get_srcSystem() != 1:
                continue
            t = msg.get_type()
            with self.lock:
                if t == "HEARTBEAT":
                    if msg.get_srcComponent() != 1 or msg.type == mavutil.mavlink.MAV_TYPE_GCS:
                        continue
                if t == "PARAM_VALUE":
                    self.last["PARAM_" + msg.param_id] = (now(), msg)
                self.last[t] = (now(), msg)
                if t == "STATUSTEXT":
                    self.texts.append((now(), msg.text))

    def get(self, t):
        with self.lock:
            v = self.last.get(t)
        return v[1] if v else None

    def mode(self):
        hb = self.get("HEARTBEAT")
        return mavutil.mode_string_v10(hb) if hb else None

    def texts_since(self, t0):
        with self.lock:
            return [(round(t - t0, 2), x) for t, x in self.texts if t >= t0]


class Remote(threading.Thread):
    """The RC remote: SITL's UDP RC input."""

    def __init__(self, instance):
        super().__init__(daemon=True)
        self.addr = ("127.0.0.1", 5501 + 10 * instance)
        self.ch = [1500] * 16
        self.ch[2] = 1000              # throttle low to arm, as a pilot does
        self.ch[CH_MODE] = PWM_LOITER
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.stop_flag = False

    def run(self):
        while not self.stop_flag:
            self.sock.sendto(struct.pack("<16H", *self.ch), self.addr)
            time.sleep(0.02)


class Gcs(threading.Thread):
    """System 255 behind the relay: heartbeats at 1 Hz, MANUAL_CONTROL at 10 Hz while sticks is set."""

    def __init__(self, port):
        super().__init__(daemon=True)
        self.conn = mavutil.mavlink_connection("udpin:127.0.0.1:%d" % port, source_system=SYSID_GCS,
                                               source_component=190)
        self.sticks = None          # (x pitch, y roll, z throttle 0..1000, r yaw)
        self.sent = 0
        self.lock = threading.Lock()
        self.stop_flag = False

    def send(self, fn, *args):
        with self.lock:
            fn(*args)

    def run(self):
        last_hb = 0
        while not self.stop_flag:
            t = now()
            if t - last_hb >= 1.0:
                self.send(self.conn.mav.heartbeat_send, mavutil.mavlink.MAV_TYPE_GCS,
                          mavutil.mavlink.MAV_AUTOPILOT_INVALID, 0, 0, 0)
                last_hb = t
            st = self.sticks
            if st is not None:
                x, y, z, r = st
                self.send(self.conn.mav.manual_control_send, 1, int(x), int(y), int(z), int(r), 0)
                self.sent += 1
            time.sleep(1.0 / MANUAL_HZ)

    def set_mode(self, watch, name, timeout=8):
        mode_id = {v: k for k, v in mavutil.mode_mapping_acm.items()}[name]
        t0 = now()
        while now() - t0 < timeout:
            self.send(self.conn.mav.set_mode_send, 1, mavutil.mavlink.MAV_MODE_FLAG_CUSTOM_MODE_ENABLED, mode_id)
            time.sleep(0.5)
            if watch.mode() == name:
                return round(now() - t0, 2)
        return None

    def release(self):
        """RC_CHANNELS_OVERRIDE with 0 on channels 1-8: give them back to the remote now."""
        self.send(self.conn.mav.rc_channels_override_send, 1, 1, *([0] * 8))


def read_param(m, name, timeout=5):
    """One parameter's value by name (other PARAM_VALUE messages are skipped)."""
    m.mav.param_request_read_send(m.target_system, m.target_component, name.encode(), -1)
    deadline = time.time() + timeout
    while time.time() < deadline:
        pv = m.recv_match(type="PARAM_VALUE", blocking=True, timeout=0.5)
        if pv and pv.param_id == name:
            return pv.param_value
    return None


def wait_for(pred, timeout, step=0.05):
    t0 = now()
    while now() - t0 < timeout:
        try:
            if pred():
                return round(now() - t0, 2)
        except Exception:
            pass
        time.sleep(step)
    return None


class Flight:
    """What the copter is doing, from the watcher."""

    def __init__(self, w):
        self.w = w

    def alt(self):
        g = self.w.get("GLOBAL_POSITION_INT")
        return g.relative_alt / 1000.0 if g else None

    def ned(self):
        p = self.w.get("LOCAL_POSITION_NED")
        return (p.x, p.y, p.z) if p else None

    def speed(self):
        g = self.w.get("GLOBAL_POSITION_INT")
        return math.hypot(g.vx, g.vy) / 100.0 if g else None

    def yaw_deg(self):
        a = self.w.get("ATTITUDE")
        return math.degrees(a.yaw) if a else None

    def body_vel(self):
        """(forward, right) m/s."""
        g, a = self.w.get("GLOBAL_POSITION_INT"), self.w.get("ATTITUDE")
        if not g or not a:
            return None
        vn, ve = g.vx / 100.0, g.vy / 100.0
        cy, sy = math.cos(a.yaw), math.sin(a.yaw)
        return (vn * cy + ve * sy, -vn * sy + ve * cy)

    def truth_ne(self):
        """The simulator's true position (lat, lon) — valid without GPS."""
        s = self.w.get("SIMSTATE")
        return (s.lat, s.lng) if s else None


def dist_m(a, b):
    """Metres between two (lat, lon) in degrees (SIMSTATE gives 1e-7 deg ints in some versions)."""
    la1, lo1 = a
    la2, lo2 = b
    if abs(la1) > 1000:
        la1, lo1, la2, lo2 = la1 / 1e7, lo1 / 1e7, la2 / 1e7, lo2 / 1e7
    dn = (la2 - la1) * 111320.0
    de = (lo2 - lo1) * 111320.0 * math.cos(math.radians(la1))
    return math.hypot(dn, de)


def rc_health(w):
    s = w.get("SYS_STATUS")
    if not s:
        return None
    bit = mavutil.mavlink.MAV_SYS_STATUS_SENSOR_RC_RECEIVER
    return bool(s.onboard_control_sensors_health & bit)


def sim_param(r, w, name, value):
    r.mav.mav.param_set_send(r.mav.target_system, r.mav.target_component, name.encode(), float(value),
                             mavutil.mavlink.MAV_PARAM_TYPE_REAL32)
    ok = wait_for(lambda: w.get("PARAM_" + name) and abs(w.get("PARAM_" + name).param_value - value) < 1e-3, 5)
    return ok is not None


def run():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("rc-failsafe", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    findings = []

    def find(text):
        findings.append(text)
        r.note("FINDING: " + text)

    try:
        remote.start()
        r.start_sitl()
        m = r.mav
        m.mav.request_data_stream_send(m.target_system, m.target_component, mavutil.mavlink.MAV_DATA_STREAM_ALL, 10, 1)
        for name in ("FS_THR_ENABLE", "FS_THR_VALUE", "RC_FS_TIMEOUT", "RC_OVERRIDE_TIME", "RC_OPTIONS",
                     "MAV_GCS_SYSID", "FS_GCS_ENABLE", "FS_EKF_ACTION", "FS_OPTIONS", "FLTMODE_CH", "LOIT_SPEED_MS"):
            v = read_param(m, name)
            r.note("  %-16s %s" % (name, "%g" % v if v is not None else "not read"))

        rev = {}
        for ch in (1, 2, 3, 4):
            v = read_param(m, "RC%d_REVERSED" % ch)
            if v is None:
                raise RuntimeError("RC%d_REVERSED not read" % ch)
            rev[ch] = int(v)
        r.note("RCn_REVERSED: %s" % rev)
        # MANUAL_CONTROL goes through the channel's reversal: a reversed
        # channel needs the GCS to flip its sign (found in the first run).
        sx = -1 if rev[2] else 1      # pitch
        sy = -1 if rev[1] else 1      # roll
        sr = -1 if rev[4] else 1      # yaw

        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500            # throttle to the middle once flying (holds height in Loiter)

        w = Watch(m, "watch")
        w.start()
        gcs = Gcs(r.ports["gcs_udp"])
        if not gcs.conn.wait_heartbeat(timeout=30):
            raise RuntimeError("no heartbeat through the relay")
        gcs.start()
        gcs.send(gcs.conn.mav.request_data_stream_send, 1, 1, mavutil.mavlink.MAV_DATA_STREAM_ALL, 10, 1)
        gw = Watch(gcs.conn, "gcs")
        gw.start()
        f = Flight(w)
        time.sleep(2)

        # Fly 120 m north in GUIDED so RTL has somewhere to go, then Loiter from the remote's switch.
        m.mav.set_position_target_local_ned_send(0, 1, 1, mavutil.mavlink.MAV_FRAME_LOCAL_NED,
                                                 0b110111111000, 120, 0, -30, 0, 0, 0, 0, 0, 0, 0, 0)
        wait_for(lambda: f.ned() and abs(f.ned()[0] - 120) < 5 and f.speed() < 0.5, 90)
        # The remote's switch has been in the Loiter position all along; the
        # pilot flies Loiter (set here over the watcher's link).
        r.check("in Loiter", gcs.set_mode(w, "LOITER") is not None, str(w.mode()))
        wait_for(lambda: f.speed() < 0.3, 20)

        # ---- 1. RC lost
        r.note("== 1. RC lost (SIM_RC_FAIL = 1)")
        t0 = now()
        sim_param(r, w, "SIM_RC_FAIL", 1)
        t_health = wait_for(lambda: rc_health(gw) is False, 10)
        t_rtl = wait_for(lambda: gw.mode() == "RTL", 10)
        texts = gw.texts_since(t0)
        r.check("GCS sees RC health lost (SYS_STATUS)", t_health is not None, "after %s s" % t_health)
        r.check("copter starts its failsafe: RTL", t_rtl is not None, "after %s s" % t_rtl)
        r.note("autopilot messages: %s" % texts)
        rcm = gw.get("RC_CHANNELS")
        r.note("RC_CHANNELS while lost: chancount %s rssi %s ch3 %s" % (rcm.chancount, rcm.rssi, rcm.chan3_raw) if rcm else "no RC_CHANNELS")
        d0 = f.ned()[0]
        time.sleep(10)
        r.check("RTL flies home", f.ned()[0] < d0 - 10, "north %.0f -> %.0f m in 10 s" % (d0, f.ned()[0]))

        # ---- 2. GCS takes control
        r.note("== 2. GCS sends neutral controls, then Loiter")
        t0 = now()
        gcs.sticks = (0, 0, 500, 0)
        t_clear = wait_for(lambda: any("Cleared" in x or "cleared" in x for _, x in gw.texts_since(t0)), 10)
        r.note("messages: %s" % gw.texts_since(t0))
        r.check("RC failsafe clears on GCS controls", t_clear is not None, "after %s s" % t_clear)
        r.note("RC health in SYS_STATUS now: %s; mode %s" % (rc_health(gw), gw.mode()))
        t_mode = gcs.set_mode(gw, "LOITER")
        r.check("GCS switches to Loiter", t_mode is not None, "after %s s" % t_mode)
        held = wait_for(lambda: gw.mode() != "LOITER", 8)
        r.check("Loiter holds (no return to RTL) for 8 s", held is None, "mode %s" % gw.mode())

        # ---- 3. The four controls
        r.note("== 3. Controls")
        wait_for(lambda: f.speed() < 0.3, 15)

        def push(st, secs):
            gcs.sticks = st
            time.sleep(secs)
            v = f.body_vel()
            gcs.sticks = (0, 0, 500, 0)
            return v

        v = push((sx * 500, 0, 500, 0), 5)
        r.check("pitch forward flies forward", v and v[0] > 2, "forward %.1f m/s, right %.1f" % v if v else "")
        t_stop = wait_for(lambda: f.speed() < 0.3, 20)
        r.check("let go: stops", t_stop is not None, "in %s s" % t_stop)
        p0, a0 = f.ned(), f.alt()
        time.sleep(8)
        p1 = f.ned()
        drift = math.hypot(p1[0] - p0[0], p1[1] - p0[1])
        r.check("let go: holds position (8 s)", drift < 2.0, "drift %.2f m, height change %.2f m" % (drift, f.alt() - a0))

        v = push((0, sy * 500, 500, 0), 5)
        r.check("roll right flies right", v and v[1] > 2, "right %.1f m/s, forward %.1f" % (v[1], v[0]) if v else "")
        wait_for(lambda: f.speed() < 0.3, 20)

        y0 = f.yaw_deg()
        push((0, 0, 500, sr * 500), 0.6)
        time.sleep(1.5)
        dy = (f.yaw_deg() - y0 + 540) % 360 - 180
        r.check("yaw right turns right", dy > 15, "turned %.0f deg for a 0.6 s press" % dy)

        a0 = f.alt()
        push((0, 0, 800, 0), 4)
        a1 = f.alt()
        r.check("throttle up climbs", a1 - a0 > 2, "%.1f -> %.1f m" % (a0, a1))
        push((0, 0, 200, 0), 4)
        a2 = f.alt()
        r.check("throttle down descends", a1 - a2 > 2, "%.1f -> %.1f m" % (a1, a2))
        time.sleep(2)
        a3 = f.alt()
        time.sleep(5)
        r.check("throttle middle holds height (5 s)", abs(f.alt() - a3) < 0.7, "change %.2f m" % (f.alt() - a3))

        # ---- 4. Slow, lossy link
        r.note("== 4. 0.5 s delay and 10 % loss each way")
        r.relay.delay_s, r.relay.loss = 0.5, 0.10
        wait_for(lambda: f.speed() < 0.3, 15)
        v = push((sx * 500, 0, 500, 0), 4)
        r.check("forward still works on a slow link", v and v[0] > 1.5, "forward %.1f m/s" % v[0] if v else "")
        t_stop = wait_for(lambda: f.speed() < 0.3, 20)
        r.check("let go still stops on a slow link", t_stop is not None, "in %s s (incl. the delay)" % t_stop)
        r.note("mode during the slow link: %s" % w.mode())
        r.relay.delay_s, r.relay.loss = 0.0, 0.0

        # ---- 5. GCS link lost too
        r.note("== 5. GCS link blackout while flying from the GCS")
        t0 = now()
        r.relay.blackout = True
        t_fs = wait_for(lambda: w.mode() == "RTL", 15)
        r.check("copter falls back to its own failsafe (RTL)", t_fs is not None, "after %s s" % t_fs)
        r.note("messages (watcher): %s" % w.texts_since(t0))
        time.sleep(3)
        r.relay.blackout = False
        t0 = now()
        t_clear = wait_for(lambda: any("leared" in x for _, x in gw.texts_since(t0)), 10)
        t_mode = gcs.set_mode(gw, "LOITER")
        r.check("link back: GCS takes control again", t_mode is not None,
                "failsafe cleared after %s s, Loiter after %s s" % (t_clear, t_mode))
        wait_for(lambda: f.speed() < 0.3, 20)

        # ---- 6. RC returns, remote throttle at the bottom
        r.note("== 6. RC returns while the GCS flies; remote throttle at the bottom")
        remote.ch[0:4] = [1500, 1500, 1000, 1500]
        a0 = f.alt()
        t0 = now()
        sim_param(r, w, "SIM_RC_FAIL", 0)
        t_back = wait_for(lambda: rc_health(gw) is True, 10)
        r.note("GCS sees RC health back after %s s; messages %s" % (t_back, gw.texts_since(t0)))
        time.sleep(8)
        r.check("GCS keeps control: height holds despite the remote's low throttle",
                abs(f.alt() - a0) < 1.5, "%.1f -> %.1f m, mode %s" % (a0, f.alt(), gw.mode()))
        rcm = gw.get("RC_CHANNELS")
        seen = rcm.chan3_raw if rcm else None
        r.note("RC_CHANNELS ch3 seen by the GCS: %s (remote sends 1000, GCS 1500)" % seen)
        if seen is not None:
            find("RC_CHANNELS shows %s while the remote sends 1000: the GCS %s see the remote's real sticks while "
                 "it overrides them" % (seen, "CAN" if abs(seen - 1000) < 30 else "can NOT"))

        # ---- 7. Remote mode switch while the GCS flies
        r.note("== 7. Remote mode switch to RTL while the GCS flies")
        remote.ch[0:4] = [1500, 1500, 1500, 1500]
        remote.ch[CH_MODE] = PWM_RTL
        t_sw = wait_for(lambda: gw.mode() == "RTL", 5)
        find("the remote's mode switch %s while the GCS overrides the sticks (%s)"
             % ("WORKS" if t_sw is not None else "does NOT work", "RTL after %s s" % t_sw if t_sw else gw.mode()))
        remote.ch[CH_MODE] = PWM_LOITER
        wait_for(lambda: gw.mode() == "LOITER", 5)
        if gw.mode() != "LOITER":
            gcs.set_mode(gw, "LOITER")
        wait_for(lambda: f.speed() < 0.3, 20)

        # ---- 8. Hand-over
        r.note("== 8. Hand-over to the remote")
        remote.ch[1] = 1300                       # remote pitch forward (pitch channel: low = forward)
        gcs.sticks = None
        t0 = now()
        t_a = wait_for(lambda: f.speed() > 1.0, 10)
        r.check("stop sending: the remote flies", t_a is not None, "after %s s (RC_OVERRIDE_TIME 3 s)" % t_a)
        remote.ch[1] = 1500
        wait_for(lambda: f.speed() < 0.3, 20)
        gcs.sticks = (0, 0, 500, 0)               # GCS takes it again
        time.sleep(2)
        remote.ch[1] = 1300
        time.sleep(1)
        r.note("remote pushing forward while the GCS holds: speed %.1f m/s" % f.speed())
        gcs.sticks = None
        gcs.release()
        t_b = wait_for(lambda: f.speed() > 1.0, 10)
        r.check("release (RC_CHANNELS_OVERRIDE 0): the remote flies sooner", t_b is not None and (t_a is None or t_b < t_a),
                "after %s s" % t_b)
        remote.ch[1] = 1500
        wait_for(lambda: f.speed() < 0.3, 20)

        # ---- 9. Unreliable GPS
        r.note("== 9. GPS off while the GCS flies in Loiter")
        sim_param(r, w, "SIM_RC_FAIL", 1)         # RC lost again
        wait_for(lambda: gw.mode() == "RTL", 10)
        gcs.sticks = (0, 0, 500, 0)
        time.sleep(2)
        gcs.set_mode(gw, "LOITER")
        wait_for(lambda: f.speed() < 0.3, 20)
        t0 = now()
        sim_param(r, w, "SIM_GPS1_ENABLE", 0)
        t_ekf = wait_for(lambda: w.mode() != "LOITER", 60)
        r.note("GPS off: mode %s after %s s; messages %s" % (w.mode(), t_ekf, w.texts_since(t0)))
        find("with GPS lost in Loiter the copter switches to %s after %s s (FS_EKF_ACTION = 1)" % (w.mode(), t_ekf))
        t_ah = gcs.set_mode(gw, "ALT_HOLD")
        r.check("GCS can switch to AltHold (limited mode) without GPS", t_ah is not None, "after %s s" % t_ah)
        a0 = f.alt()
        held = wait_for(lambda: gw.mode() != "ALT_HOLD", 12)
        r.check("AltHold stays (no forced landing) for 12 s", held is None, "mode %s" % gw.mode())
        r.check("throttle middle holds height in AltHold", abs(f.alt() - a0) < 2.0, "%.1f -> %.1f m" % (a0, f.alt()))
        p0 = f.truth_ne()
        push((sx * 500, 0, 500, 0), 3)
        time.sleep(1)
        p1 = f.truth_ne()
        if p0 and p1:
            r.check("pitch moves it in AltHold (true position)", dist_m(p0, p1) > 3, "%.1f m" % dist_m(p0, p1))
        sim_param(r, w, "SIM_GPS1_ENABLE", 1)
        t_gps = wait_for(lambda: gcs.set_mode(gw, "LOITER", timeout=2) is not None, 90, step=1)
        r.check("GPS back: Loiter accepted again", t_gps is not None, "after %s s" % t_gps)

        # ---- end
        gcs.set_mode(gw, "LAND")
        r.check("landed and disarmed",
                wait_for(lambda: not (w.get("HEARTBEAT").base_mode & mavutil.mavlink.MAV_MODE_FLAG_SAFETY_ARMED), 180)
                is not None)
        r.note("MANUAL_CONTROL messages sent: %d" % gcs.sent)
    except Exception as e:
        import traceback
        traceback.print_exc()
        r.check("scenario ran to the end", False, repr(e))
    finally:
        remote.stop_flag = True
        summary = "## Findings\n\n" + "\n".join("- " + x for x in findings) if findings else ""
        verdict = r.write_log(summary)
        r.stop()
    return verdict


if __name__ == "__main__":
    print(run())
