"""Try the GCS failsafe by hand: SITL + a simulated remote + the app on screen.

Starts the 22-inch copter in SITL (its own parameters), a simulated RC remote
(sticks centred, mode switch on Loiter), the Skywin GCS on your screen
(build/Debug, a throw-away data folder: your own database and settings are
not touched; nothing auto-connects to USB), takes off to 30 m in Loiter, and
then waits for your commands here, while you watch and click in the app.

    python3 custom/tools/sitl/manual_rc_test.py

Commands (type one and press Enter):

    cut        the remote's signal is lost   (SIM_RC_FAIL = 1)
    back       the remote's signal returns   (SIM_RC_FAIL = 0)
    flip       the remote's pilot flips a switch (channel 6): "I want control"
    rtl        the remote's mode switch to RTL     (channel 7, position 6)
    loiter     the remote's mode switch to Loiter  (channel 7, position 4)
    low        the remote's throttle to the bottom
    mid        the remote's throttle to the middle
    gpsoff     the GPS stops                  (SIM_GPS1_ENABLE = 0)
    gpson      the GPS comes back
    slow       radio link: 0.4 s each way, 10 % lost
    fast       radio link: back to normal
    black N    radio link: nothing at all for N seconds (e.g. black 2)
    status     the drone's mode, height and the remote's switches
    land       land (LAND mode) and end
    quit       end now (stops SITL and the app)

A typical first try: cut -> the app asks -> "Fly from the GCS" -> fly with the
on-screen pad -> back -> flip -> the app asks to hand over -> mid -> "Check
the remote's throttle" -> tick the waiver -> hand over.
"""

import os
import subprocess
import sys
import time

import sitl_common as c
import sim_22inch as s22
from sc_rc_failsafe import Remote, CH_MODE, PWM_LOITER, PWM_RTL

INSTANCE = 15
CH_SWITCH = 5                   # channel 6: any switch the remote's pilot flips to ask for control


def status(r, remote):
    m = r.mav
    while m.recv_match(blocking=False) is not None:    # drop what queued up: show the latest
        pass
    hb = m.recv_match(type="HEARTBEAT", blocking=True, timeout=3)
    pos = m.recv_match(type="GLOBAL_POSITION_INT", blocking=True, timeout=3)
    mode = mavutil_mode(m, hb)
    alt = pos.relative_alt / 1000.0 if pos else float("nan")
    print("  mode %s, %.1f m up; remote: %s, throttle %d, mode switch %d, switch6 %d; link: delay %.1f s, loss %d %%%s"
          % (mode, alt, "LOST" if remote.cut else "ok", remote.ch[2], remote.ch[CH_MODE], remote.ch[CH_SWITCH],
             r.relay.delay_s, round(r.relay.loss * 100), ", BLACKOUT" if r.relay.blackout else ""), flush=True)


def mavutil_mode(m, hb):
    try:
        return m.flightmode if hb else "?"
    except Exception:
        return "?"


def main():
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    sim_args = ["-f", "x", "--model", "x:%s" % s22.MODEL, "-l", "9.0481706,38.8186616,2632.2,0"]
    r = c.Run("manual-rc", "ArduCopter", INSTANCE, params=params, sim_args=sim_args)
    remote = Remote(INSTANCE)
    remote.cut = False
    try:
        print("Starting SITL and the simulated remote ...", flush=True)
        remote.start()
        # sim_vehicle.py tries to open a terminal window when it sees a display
        # (and that crashes here): start SITL without one, the app with it.
        display = {k: os.environ.pop(k) for k in ("DISPLAY", "WAYLAND_DISPLAY") if k in os.environ}
        try:
            r.start_sitl()
        finally:
            os.environ.update(display)
        m = r.mav
        print("Starting the app on your screen ...", flush=True)
        r.write_gcs_settings()
        env = r.gcs_env()
        if not os.environ.get("MANUAL_RC_OFFSCREEN"):  # (only for checking this script without a screen)
            env.pop("QT_QPA_PLATFORM", None)            # on screen, not offscreen
        log = open(os.path.join(r.work, "gcs.log"), "a")
        r.gcs = subprocess.Popen([c.GCS_BIN, "--allow-multiple"], env=env, cwd=r.work, stdout=log,
                                 stderr=subprocess.STDOUT, start_new_session=True)
        print("Taking off to 30 m ...", flush=True)
        if not r.take_off(30):
            raise RuntimeError("take-off failed")
        remote.ch[2] = 1500                         # throttle centred: Loiter holds the height
        time.sleep(3)
        if not c.set_mode(m, "LOITER"):
            print("  (could not switch to Loiter)")
        print("\nReady: flying at 30 m in Loiter. The app is connected (UDP %d).\n"
              "Type a command (cut, back, flip, rtl, loiter, low, mid, gpsoff, gpson, slow, fast, black N,\n"
              "status, land, quit):" % r.ports["gcs_udp"], flush=True)
        while True:
            try:
                line = input("> ").strip().lower()
            except EOFError:
                break
            if not line:
                continue
            cmd, _, arg = line.partition(" ")
            if cmd == "cut":
                c.param_set(m, "SIM_RC_FAIL", 1); remote.cut = True
                print("  remote signal LOST: the app should ask within a few seconds")
            elif cmd == "back":
                c.param_set(m, "SIM_RC_FAIL", 0); remote.cut = False
                print("  remote signal back. While the GCS flies, the app cannot tell until a switch moves: type flip")
            elif cmd == "flip":
                remote.ch[CH_SWITCH] = 1900 if remote.ch[CH_SWITCH] < 1700 else 1100
                print("  switch 6 flipped")
            elif cmd == "rtl":
                remote.ch[CH_MODE] = PWM_RTL; print("  mode switch: RTL")
            elif cmd == "loiter":
                remote.ch[CH_MODE] = PWM_LOITER; print("  mode switch: Loiter")
            elif cmd == "low":
                remote.ch[2] = 1000; print("  remote throttle at the bottom")
            elif cmd == "mid":
                remote.ch[2] = 1500; print("  remote throttle in the middle")
            elif cmd == "gpsoff":
                c.param_set(m, "SIM_GPS1_ENABLE", 0); print("  GPS off: the drone lands by itself after ~8 s unless in AltHold")
            elif cmd == "gpson":
                c.param_set(m, "SIM_GPS1_ENABLE", 1); print("  GPS on: trusted again after 10 s of good readings")
            elif cmd == "slow":
                r.relay.delay_s, r.relay.loss = 0.4, 0.10; print("  link slow and lossy")
            elif cmd == "fast":
                r.relay.delay_s, r.relay.loss = 0.0, 0.0; print("  link normal")
            elif cmd == "black":
                secs = float(arg or 2)
                r.relay.blackout = True
                print("  link cut for %.1f s ..." % secs, flush=True)
                time.sleep(secs)
                r.relay.blackout = False
                print("  link back")
            elif cmd == "status":
                status(r, remote)
            elif cmd == "land":
                c.param_set(m, "SIM_RC_FAIL", 0); remote.cut = False
                remote.ch[CH_MODE] = PWM_LOITER
                r.relay.delay_s, r.relay.loss, r.relay.blackout = 0.0, 0.0, False
                c.set_mode(m, "LAND")
                print("  landing ...", flush=True)
                print("  disarmed" if c.wait_armed(m, False, 180) else "  still armed after 3 min")
                break
            elif cmd in ("quit", "exit", "q"):
                break
            else:
                print("  unknown command")
    except KeyboardInterrupt:
        pass
    except Exception as e:
        print("Stopped: %r" % e)
    finally:
        print("Stopping SITL and the app ...", flush=True)
        remote.stop_flag = True
        r.stop()


if __name__ == "__main__":
    main()
