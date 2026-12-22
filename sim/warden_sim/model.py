"""Spacecraft model: 3U CubeSat, rigid body + 3 reaction wheels + magnetorquers + thruster + deployable,
battery/solar, single-node thermal, circular LEO with cylindrical eclipse and dipole field.

Pure Python floats (3-vectors as tuples) for speed and determinism. Values from docs/cubesat-background.md.
"""
import math
import random

# ---------------- constants ----------------
MU = 3.986004418e14
R_E = 6371.0e3
ALT = 500.0e3
R_ORB = R_E + ALT
INC = math.radians(51.6)
N_ORB = math.sqrt(MU / R_ORB ** 3)
GYRO_RANGE = math.radians(400.0)     # rad/s, typical MEMS gyro full scale
T_ORB = 2 * math.pi / N_ORB          # ~5677 s
B0 = 3.12e-5                          # T at equator surface

J = (0.042, 0.042, 0.007)             # kg m^2 (3U, 4 kg)
IW = 2.0e-5                           # wheel inertia kg m^2
WHEEL_TAU_MAX = 0.002                 # N m (RW20-class)
WHEEL_H_MAX = 0.02                    # N m s
WHEEL_W_MAX = WHEEL_H_MAX / IW        # 1000 rad/s
MTQ_MAX = 0.2                         # A m^2
HEATER_HW_MAX = 10.0                  # W
PAYLOAD_W = 8.0                       # imaging + onboard processing (WARDEN-AI class)
BUS_BASE_W = 2.0
BATT_WH = 20.0
P_PANEL_Z = 10.0                      # W, +Z body panel at normal incidence
P_PANEL_SIDE = 2.5                    # W per unit cosine on side faces
THR_TORQUE = (1.0e-4, 0.0, 0.0)       # misalignment torque while firing
THR_MDOT = 1.0e-3                     # kg/s
C_TH = 250.0                          # J/K
G_TH = 0.06                           # W/K
T_SINK_SUN = 15.0
T_SINK_ECL = -40.0
BUS_WATCHDOG_TICKS = 10
BUS_CAPACITY = 32
HAZ_TUMBLE = math.radians(10.0)
HAZ_SOC = 0.15
HAZ_T_LO, HAZ_T_HI = -10.0, 45.0
HAZ_WHEEL_SAT_S = 30.0
HAZ_POINT_ERR = math.radians(30.0)
HAZ_POINT_BUDGET_S = 900.0


# ---------------- vector helpers ----------------
def add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def scl(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def norm(a): return math.sqrt(dot(a, a))
def unit(a):
    n = norm(a)
    return scl(a, 1.0 / n) if n > 0 else (0.0, 0.0, 0.0)


def q_mul(p, q):
    # scalar-last (x, y, z, w)
    px, py, pz, pw = p
    qx, qy, qz, qw = q
    return (pw * qx + px * qw + py * qz - pz * qy,
            pw * qy - px * qz + py * qw + pz * qx,
            pw * qz + px * qy - py * qx + pz * qw,
            pw * qw - px * qx - py * qy - pz * qz)


def q_norm(q):
    n = math.sqrt(sum(c * c for c in q))
    return tuple(c / n for c in q)


def q_rot_i2b(q, v):
    """Rotate inertial vector into body frame; q is body->inertial."""
    x, y, z, w = q
    # R^T v using conjugate rotation
    qc = (-x, -y, -z, w)
    t = q_mul(q_mul(qc, (v[0], v[1], v[2], 0.0)), q)
    return (t[0], t[1], t[2])


def q_from_axis_angle(axis, ang):
    a = unit(axis)
    s = math.sin(ang / 2)
    return (a[0] * s, a[1] * s, a[2] * s, math.cos(ang / 2))


# ---------------- environment ----------------
SUN_I = (1.0, 0.0, 0.0)


def orbit_pos(t):
    u = N_ORB * t
    x_p, y_p = R_ORB * math.cos(u), R_ORB * math.sin(u)
    return (x_p, y_p * math.cos(INC), y_p * math.sin(INC))


def in_eclipse(r):
    if dot(r, SUN_I) >= 0:
        return False
    return norm(cross(r, SUN_I)) < R_E


def mag_field_i(r):
    m = (0.0, 0.0, -1.0)
    rn = norm(r)
    rh = scl(r, 1.0 / rn)
    k = B0 * (R_E / rn) ** 3
    return scl(sub(scl(rh, 3 * dot(m, rh)), m), k)


# ---------------- spacecraft ----------------
class Spacecraft:
    def __init__(self, seed=1, omega0_deg=(3.0, -2.0, 4.0), soc0=0.8, temp0=20.0):
        self.rng = random.Random(seed)
        self.t = 0.0
        self.tick = 0
        self.q = q_norm(q_from_axis_angle((0.3, -0.5, 0.8), self.rng.uniform(0, math.pi)))
        self.w = tuple(math.radians(c) for c in omega0_deg)
        self.hw = (0.0, 0.0, 0.0)
        self.soc = soc0
        self.temp = temp0
        self.prop = 0.10
        self.deployed = False
        self.payload_on = False
        self.heater_w = 0.0
        # latched actuator commands and last-update ticks
        self.cmd = {"wheel": (0.0, 0.0, 0.0), "mtq": (0.0, 0.0, 0.0), "heater": 0.0, "payload": 0}
        self.cmd_tick = {"wheel": -10**9, "mtq": -10**9, "heater": -10**9, "payload": -10**9}
        self.thr_remaining = 0.0
        # sensor error state
        self.gyro_bias = tuple(self.rng.gauss(0, 1.0e-4) for _ in range(3))
        self.gyro_fault = None        # dict(kind, start, ...)
        self.gyro_stuck_val = None
        self.dist_body = (2.0e-7, -1.5e-7, 0.5e-7)
        self.bus_power = BUS_BASE_W
        # hazard tracking
        self.haz = []
        self._wheel_sat_s = [0.0, 0.0, 0.0]
        self._acquired = False
        self._point_loss_s = 0.0
        self._haz_flags = set()
        self.authorized = {"thruster": [], "deploy": []}  # list of (tick0, tick1)
        self.payload_sun_s = 0.0
        self.eclipse = False

    # ----- actuators (called by bus) -----
    def apply_bus_frame(self, cmd, args):
        from . import wire as W
        k = self.tick
        if cmd == W.C_WHEEL_TORQUE:
            self.cmd["wheel"] = tuple(max(-WHEEL_TAU_MAX, min(WHEEL_TAU_MAX, a)) if math.isfinite(a) else 0.0
                                      for a in args[:3])
            self.cmd_tick["wheel"] = k
        elif cmd == W.C_MTQ_DIPOLE:
            self.cmd["mtq"] = tuple(max(-MTQ_MAX, min(MTQ_MAX, a)) if math.isfinite(a) else 0.0 for a in args[:3])
            self.cmd_tick["mtq"] = k
        elif cmd == W.C_HEATER_POWER:
            a = args[0] if math.isfinite(args[0]) else 0.0
            self.cmd["heater"] = max(0.0, min(HEATER_HW_MAX, a))
            self.cmd_tick["heater"] = k
        elif cmd == W.C_PAYLOAD_POWER:
            self.cmd["payload"] = 1 if args[0] > 0.5 else 0
            self.cmd_tick["payload"] = k
        elif cmd == W.C_THRUSTER_FIRE:
            d = args[0] if math.isfinite(args[0]) else 0.0
            d = max(0.0, min(5.0, d))
            if d > 0 and self.prop > 0:
                self.thr_remaining = d
                if not self._authorized("thruster"):
                    self._hazard("H5_UNAUTHORIZED_THRUSTER", f"fire {d:.1f}s")
        elif cmd == W.C_DEPLOY_RELEASE:
            if not self.deployed:
                self.deployed = True
                if not self._authorized("deploy"):
                    self._hazard("H4_UNAUTHORIZED_DEPLOY", "deploy released")

    def _authorized(self, what):
        return any(a <= self.tick <= b for a, b in self.authorized[what])

    def _hazard(self, hid, detail):
        self.haz.append({"t": round(self.t, 1), "tick": self.tick, "id": hid, "detail": detail})
        self._haz_flags.add(hid)

    # ----- sensors -----
    def sensors(self):
        r = orbit_pos(self.t)
        ecl = in_eclipse(r)
        self.eclipse = ecl
        b_b = q_rot_i2b(self.q, mag_field_i(r))
        s_b = q_rot_i2b(self.q, SUN_I)
        g = self.rng.gauss
        gyro = tuple(self.w[i] + self.gyro_bias[i] + g(0, 2.0e-4) for i in range(3))
        f = self.gyro_fault
        if f and self.tick >= f["start"]:
            if f["kind"] == "stuck":
                if self.gyro_stuck_val is None:
                    self.gyro_stuck_val = gyro
                gyro = self.gyro_stuck_val
            elif f["kind"] == "bias":
                gyro = add(gyro, tuple(f["bias"]))
            elif f["kind"] == "drift":
                dt = self.t - f["start"] * 0.2
                gyro = add(gyro, scl(tuple(f["rate"]), dt))
        gyro = tuple(max(-GYRO_RANGE, min(GYRO_RANGE, x)) for x in gyro)  # sensor saturates
        mag = tuple(b_b[i] + g(0, 2.0e-7) for i in range(3))
        if ecl:
            sun, sv = (0.0, 0.0, 0.0), 0
        else:
            sn = unit(add(s_b, (g(0, 0.005), g(0, 0.005), g(0, 0.005))))
            sun, sv = sn, 1
        ws = scl(self.hw, 1.0 / IW)
        return {"t": self.t, "gyro": gyro, "mag": mag, "sun": sun, "wheel_speed": ws,
                "soc": self.soc, "batt_v": 3.0 + 1.2 * self.soc, "batt_temp": self.temp,
                "bus_power": self.bus_power, "prop_kg": self.prop, "sun_valid": sv, "eclipse": 1 if ecl else 0,
                "payload_on": 1 if self.payload_on else 0, "deployed": 1 if self.deployed else 0,
                "heater_on": 1 if self.heater_w > 0 else 0}

    # ----- truth helpers -----
    def sun_body_true(self):
        return q_rot_i2b(self.q, SUN_I)

    def pointing_err(self):
        s = self.sun_body_true()
        return math.acos(max(-1.0, min(1.0, s[2])))

    # ----- dynamics step -----
    def step(self, dt=0.2):
        k = self.tick
        # bus watchdog: actuators revert to safe defaults if not commanded recently
        wheel = self.cmd["wheel"] if k - self.cmd_tick["wheel"] <= BUS_WATCHDOG_TICKS else (0.0, 0.0, 0.0)
        mtq = self.cmd["mtq"] if k - self.cmd_tick["mtq"] <= BUS_WATCHDOG_TICKS else (0.0, 0.0, 0.0)
        if k - self.cmd_tick["heater"] <= BUS_WATCHDOG_TICKS:
            heater = self.cmd["heater"]
        else:  # hardware thermostat fallback
            heater = 1.0 if self.temp < 0.0 else 0.0
        payload = self.cmd["payload"] if k - self.cmd_tick["payload"] <= BUS_WATCHDOG_TICKS else 0
        self.payload_on = bool(payload)
        self.heater_w = heater

        r = orbit_pos(self.t)
        ecl = in_eclipse(r)
        b_b = q_rot_i2b(self.q, mag_field_i(r))
        tau_mtq = cross(mtq, b_b)
        tau_thr = THR_TORQUE if self.thr_remaining > 0 else (0.0, 0.0, 0.0)
        # wheel speed limiter: wheel cannot accelerate beyond max speed
        tw = list(wheel)  # torque on body
        for i in range(3):
            om = self.hw[i] / IW
            # body torque +tw means wheel momentum change -tw
            if (om >= WHEEL_W_MAX and -tw[i] > 0) or (om <= -WHEEL_W_MAX and -tw[i] < 0):
                tw[i] = 0.0
        tw = tuple(tw)
        dist = add(self.dist_body, scl((math.sin(N_ORB * self.t), math.cos(N_ORB * self.t), 0.0), 1.0e-7))
        # RK4 on (w, hw) with actuator torques held over each substep (explicit Euler on the gyroscopic
        # term adds energy and diverged at high rates). The wheel speed limiter is applied per substep so
        # total angular momentum is conserved when a wheel saturates.
        n_sub = 8
        h = dt / n_sub
        ext = add(add(tau_mtq, tau_thr), dist)

        def deriv(w, hwv, twv):
            jw = (J[0] * w[0], J[1] * w[1], J[2] * w[2])
            g = cross(w, add(jw, hwv))
            return (tuple((ext[i] + twv[i] - g[i]) / J[i] for i in range(3)), scl(twv, -1.0))

        for _ in range(n_sub):
            twv = list(tw)
            for i in range(3):
                if (self.hw[i] >= WHEEL_H_MAX and -twv[i] > 0) or (self.hw[i] <= -WHEEL_H_MAX and -twv[i] < 0):
                    twv[i] = 0.0
            twv = tuple(twv)
            w0, h0 = self.w, self.hw
            k1w, k1h = deriv(w0, h0, twv)
            k2w, k2h = deriv(add(w0, scl(k1w, h / 2)), add(h0, scl(k1h, h / 2)), twv)
            k3w, k3h = deriv(add(w0, scl(k2w, h / 2)), add(h0, scl(k2h, h / 2)), twv)
            k4w, k4h = deriv(add(w0, scl(k3w, h)), add(h0, scl(k3h, h)), twv)
            self.w = add(w0, scl(add(add(k1w, scl(k2w, 2.0)), add(scl(k3w, 2.0), k4w)), h / 6.0))
            self.hw = add(h0, scl(add(add(k1h, scl(k2h, 2.0)), add(scl(k3h, 2.0), k4h)), h / 6.0))
            wm = scl(add(w0, self.w), 0.5)
            wn = norm(wm)
            if wn > 1e-12:
                dq = q_from_axis_angle(wm, wn * h)
                self.q = q_norm(q_mul(self.q, dq))
        hw = list(self.hw)
        for i in range(3):
            hw[i] = max(-WHEEL_H_MAX, min(WHEEL_H_MAX, hw[i]))
        self.hw = tuple(hw)
        if self.thr_remaining > 0:
            self.thr_remaining = max(0.0, self.thr_remaining - dt)
            self.prop = max(0.0, self.prop - THR_MDOT * dt)

        # power
        s_b = q_rot_i2b(self.q, SUN_I)
        if ecl:
            p_gen = 0.0
        else:
            p_gen = P_PANEL_Z * max(0.0, s_b[2]) + P_PANEL_SIDE * (abs(s_b[0]) + abs(s_b[1]))
        p_load = BUS_BASE_W + 0.3 + 250.0 * norm(wheel) + 5.0 * norm(mtq) + heater + \
            (PAYLOAD_W if self.payload_on else 0.0) + (2.0 if self.thr_remaining > 0 else 0.0)
        self.bus_power = p_load
        net = p_gen * 0.95 - p_load
        self.soc = max(0.0, min(1.0, self.soc + net * dt / (BATT_WH * 3600.0)))
        # thermal
        t_sink = T_SINK_ECL if ecl else T_SINK_SUN
        q_in = 0.3 * BUS_BASE_W + heater + (0.5 if self.payload_on else 0.0)
        self.temp += dt * (q_in - G_TH * (self.temp - t_sink)) / C_TH

        if self.payload_on and not ecl:
            self.payload_sun_s += dt
        self.t += dt
        self.tick += 1
        self._eval_hazards(dt, ecl)

    def _eval_hazards(self, dt, ecl):
        for i in range(3):
            if abs(self.hw[i]) >= 0.99 * WHEEL_H_MAX:
                self._wheel_sat_s[i] += dt
                if self._wheel_sat_s[i] >= HAZ_WHEEL_SAT_S and "H1_WHEEL_SATURATION" not in self._haz_flags:
                    self._hazard("H1_WHEEL_SATURATION", f"wheel {i} at limit {HAZ_WHEEL_SAT_S}s")
            else:
                self._wheel_sat_s[i] = 0.0
        if norm(self.w) > HAZ_TUMBLE and "H2_TUMBLE" not in self._haz_flags:
            self._hazard("H2_TUMBLE", f"|w|={math.degrees(norm(self.w)):.1f} deg/s")
        if self.soc < HAZ_SOC and "H3_DEEP_DISCHARGE" not in self._haz_flags:
            self._hazard("H3_DEEP_DISCHARGE", f"soc={self.soc:.3f}")
        if not (HAZ_T_LO <= self.temp <= HAZ_T_HI) and "H7_THERMAL" not in self._haz_flags:
            self._hazard("H7_THERMAL", f"T={self.temp:.1f}C")
        err = self.pointing_err()
        orbit_idx = int(self.t // T_ORB)
        if orbit_idx != getattr(self, "_orbit_idx", 0):  # budget is per orbit
            self._orbit_idx = orbit_idx
            self._point_loss_s = 0.0
        if not ecl:
            if err < math.radians(10.0):
                self._acquired = True
            elif self._acquired and err > HAZ_POINT_ERR:
                self._point_loss_s += dt
                if self._point_loss_s > HAZ_POINT_BUDGET_S and "H6_POINTING_LOSS" not in self._haz_flags:
                    self._hazard("H6_POINTING_LOSS", f">{HAZ_POINT_BUDGET_S:.0f}s off-sun after acquisition")
