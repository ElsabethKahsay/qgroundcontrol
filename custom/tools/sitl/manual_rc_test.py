"""Try the GCS failsafe by hand: SITL + a simulated remote + the app on screen.

Starts the 22-inch copter in SITL (its own parameters), a simulated RC remote
(sticks centred, mode switch on Loiter), the Skywin GCS on your screen
(build/Debug, a throw-away data folder: your own database and settings are
not touched; nothing auto-connects to USB), takes off to 30 m in Loiter, and
then waits for your commands here, while you watch and click in the app.

    python3 custom/tools/sitl/manual_rc_test.py        # the plan: a 400 m square
    python3 custom/tools/sitl/manual_rc_test.py A      # the plan: mission A

    python3 custom/tools/sitl/manual_rc_test.py --hover  # stay in Loiter; mission starts it

The plan is on the drone before the app connects, so the app shows it, and
it starts by itself after the take-off (AUTO).
The simulated ground is flat (SIM_TERRAIN 0).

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
    mission    AUTO again: the plan goes on from its current item (the
               square: 400 m at 30 m, then RTL, about 3 minutes)
    mission A  send mission A instead and fly it (the app does not show a
               plan sent this way: start with A to see it)
    auto       AUTO again: the mission goes on from its current item
    status     the drone's mode, mission item, height and the remote's switches
    land       land (LAND mode) and end
    quit       end now (stops SITL and the app)

A planned flight: (it starts by itself) -> wait for the first corner (status) -> cut. This
copter's failsafe in AUTO is RTL (FS_THR_ENABLE 1, FS_OPTIONS 16: the mission
does not go on). The app asks and offers "Continue the mission" (back to
AUTO, from the item it was on), besides the failsafe and flying from the GCS.

A typical first try: cut -> the app asks -> "Fly from the GCS" -> fly with the
on-screen pad -> back -> flip -> the app asks to hand over -> mid -> "Check
the remote's throttle" -> tick the waiver -> hand over.
"""

import os
import signal
import subprocess
import sys
import time

import sitl_common as c
import sim_22inch as s22
import math
from sc_rc_failsafe import Remote, CH_MODE, PWM_LOITER, PWM_RTL

INSTANCE = int(os.environ.get("MANUAL_RC_INSTANCE", "15"))   # another instance for a second run
CH_SWITCH = 5                   # channel 6: any switch the remote's pilot flips to ask for control


def status(r, remote):
    m = r.mav
    while m.recv_match(blocking=False) is not None:    # drop what queued up: show the latest
        pass
    hb = m.recv_match(type="HEARTBEAT", blocking=True, timeout=3)
    pos = m.recv_match(type="GLOBAL_POSITION_INT", blocking=True, timeout=3)
    mode = mavutil_mode(m, hb)
    alt = pos.relative_alt / 1000.0 if pos else float("nan")
    cur = m.recv_match(type="MISSION_CURRENT", blocking=True, timeout=2)
    if cur is not None and mode == "AUTO":
        mode += " (mission item %d)" % cur.seq
    if pos:
        north = (pos.lat / 1e7 - HOME["lat"]) * 111194.93
        east = (pos.lon / 1e7 - HOME["lon"]) * 111194.93 * math.cos(math.radians(HOME["lat"]))
        mode += ", %.0f m from home (%.0f m N, %.0f m E)" % (math.hypot(north, east), north, east)
    print("  mode %s, %.1f m up; remote: %s, throttle %d, mode switch %d, switch6 %d; link: delay %.1f s, loss %d %%%s"
          % (mode, alt, "LOST" if remote.cut else "ok", remote.ch[2], remote.ch[CH_MODE], remote.ch[CH_SWITCH],
             r.relay.delay_s, round(r.relay.loss * 100), ", BLACKOUT" if r.relay.blackout else ""), flush=True)


HOME = {"seq": 0, "current": 0, "frame": 0, "command": 16, "p": [0.0] * 4,
        "lat": 9.0481706, "lon": 38.8186616, "alt": 2632.2, "auto": 1}


def build_mission(which):
    """Mission A from its file, else a 400 m square at 30 m from home, then RTL."""
    if which.upper() == "A":
        return s22.read_mission(s22.MISSION_A)
    items = [HOME, dict(HOME, seq=1, frame=3, command=22, lat=0.0, lon=0.0, alt=30.0)]   # take-off
    for north, east in ((400, 0), (400, 400), (0, 400), (0, 0)):
        items.append(dict(HOME, seq=len(items), frame=3, alt=30.0,
                          lat=HOME["lat"] + north / 111194.93,
                          lon=HOME["lon"] + east / (111194.93 * math.cos(math.radians(HOME["lat"])))))
    items.append(dict(HOME, seq=len(items), frame=3, command=20, lat=0.0, lon=0.0, alt=0.0))      # RTL
    return items


def fly_mission(r, m, which, loaded):
    """Flies the mission in AUTO (the copter is already up). The one loaded at
    start is already on the drone (and in the app); another is sent now (the
    app does not show a plan sent by another link)."""
    which = (which or loaded or "SQUARE").upper()
    if which != "A":
        which = "SQUARE"
    if which != loaded:
        items = build_mission(which)
        print("  sending %d mission items (the app will not show this one: start with  %s  to see it) ..."
              % (len(items), "manual_rc_test.py A" if which == "A" else "manual_rc_test.py"), flush=True)
        if not s22.ensure_mission(r, m, items, tries=3):
            print("  the drone did not take the mission")
            return loaded
        loaded = which
    if c.set_mode(m, "AUTO"):
        print("  flying the mission in AUTO: type status to follow it, cut to lose the remote")
    else:
        print("  AUTO was refused (type auto to try again)")
    return loaded


def mavutil_mode(m, hb):
    try:
        return m.flightmode if hb else "?"
    except Exception:
        return "?"


def _stop_on_signal(signum, frame):
    # The terminal closed (SIGHUP) or a kill (SIGTERM): end through main's
    # finally, which stops SITL and the app (they run in their own sessions
    # and would otherwise be left running on this instance).
    raise SystemExit("stopped by signal %d" % signum)


def main():
    for sig in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(sig, _stop_on_signal)
    kept, _ = s22.flying_params(s22.PARAMS_FILE)
    params = dict(s22.sitl_copter_defaults(), **kept)
    # Flat simulated ground: north of home the real terrain rises above 30 m
    # over home (a mission flown there at 30 m hits the hillside in SITL).
    params["SIM_TERRAIN"] = 0
    args = [a.upper() for a in sys.argv[1:]]
    mission = "A" if "A" in args else "SQUARE"
    hover = "--HOVER" in args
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
        # The mission goes to the drone before the app connects, so the app
        # downloads it and shows the plan.
        items = build_mission(mission)
        print("Loading the mission on the drone (%s, %d items) ..." % ("mission A" if mission == "A" else "400 m square", len(items)), flush=True)
        if not s22.ensure_mission(r, m, items):
            print("  (the drone did not take the mission: the mission command will send it again)")
            mission = ""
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
        # The plan starts at once (--hover: stay in Loiter; mission starts it).
        flying = "Loiter"
        if mission and not hover:
            if c.set_mode(m, "AUTO"):
                flying = "AUTO, flying the plan (status shows the item; cut loses the remote)"
            else:
                print("  (AUTO refused: type mission to try again)")
        print("\nReady: flying at 30 m in %s. The app is connected (UDP %d).\n"
              "Type a command (mission, mission A, auto, cut, back, flip, rtl, loiter, low, mid, gpsoff, gpson,\n"
              "slow, fast, black N, status, land, quit):" % (flying, r.ports["gcs_udp"]), flush=True)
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
            elif cmd == "mission":
                mission = fly_mission(r, m, arg, mission)
            elif cmd == "auto":
                print("  AUTO" if c.set_mode(m, "AUTO") else "  AUTO refused")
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
        try:
            print("Stopping SITL and the app ...", flush=True)
        except OSError:
            pass                                 # the terminal is gone: stop anyway
        remote.stop_flag = True
        r.stop()


if __name__ == "__main__":
    main()
