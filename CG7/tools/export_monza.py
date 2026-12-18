#!/usr/bin/env python3
"""
CG7 - Monza export from FastF1 (open source F1 timing/telemetry library).

Loads the fastest lap of the 2024 Italian GP qualifying session at Monza and writes:
  data/monza_track.txt   - centerline (from real car position telemetry X/Y/Z),
                           speed/throttle/brake/gear/time along the lap, corners
  images/monza_height.png - heightmap (grayscale) built from the track elevation (Z),
                            used exactly like the CG7 heightmap lab
  images/monza_color.png  - diffuse color map for the terrain (grass / run-off areas)

Run from the CG7/CG7 project folder:
    python tools/export_monza.py [year] [session]
"""
import os
import sys

import numpy as np
import fastf1
from scipy.ndimage import gaussian_filter1d, gaussian_filter, zoom
from scipy.spatial import cKDTree
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)            # CG7/CG7
DATA_DIR = os.path.join(PROJECT, "data")
IMG_DIR = os.path.join(PROJECT, "images")
CACHE_DIR = os.path.join(HERE, "fastf1_cache")

STEP_M = 4.0         # resampling step along the lap (meters)
TERRAIN_RES = 512    # heightmap resolution (pixels per side)
TERRAIN_PAD = 250.0  # meters of terrain around the circuit bounding box


def main():
    year = int(sys.argv[1]) if len(sys.argv) > 1 else 2024
    sess_name = sys.argv[2] if len(sys.argv) > 2 else "Q"

    os.makedirs(DATA_DIR, exist_ok=True)
    os.makedirs(IMG_DIR, exist_ok=True)
    os.makedirs(CACHE_DIR, exist_ok=True)
    fastf1.Cache.enable_cache(CACHE_DIR)

    print(f"Loading FastF1 session {year} Monza {sess_name} ...")
    session = fastf1.get_session(year, "Monza", sess_name)
    session.load(laps=True, telemetry=True, weather=False, messages=False)

    lap = session.laps.pick_fastest()
    tel = lap.get_telemetry()
    driver = str(lap["Driver"])
    lap_time = lap["LapTime"].total_seconds()
    print(f"Fastest lap: {driver} {lap_time:.3f}s, {len(tel)} telemetry samples")

    # ---- raw telemetry (FastF1 positions are in 1/10 m) ----
    X = tel["X"].to_numpy(float) / 10.0
    Y = tel["Y"].to_numpy(float) / 10.0
    Z = tel["Z"].to_numpy(float) / 10.0
    t = tel["Time"].dt.total_seconds().to_numpy(float)
    spd = tel["Speed"].to_numpy(float)
    thr = tel["Throttle"].to_numpy(float)
    brk = tel["Brake"].to_numpy(float).astype(float)
    gear = tel["nGear"].to_numpy(float)
    # DRS flap state from the car (FastF1 / F1 live timing): 10, 12, 14 = flap open
    drs = (tel["DRS"].to_numpy(float) >= 10).astype(float)

    ok = ~(np.isnan(X) | np.isnan(Y) | np.isnan(Z) | np.isnan(t))
    X, Y, Z, t, spd, thr, brk, gear, drs = (a[ok] for a in (X, Y, Z, t, spd, thr, brk, gear, drs))

    # ---- arc length from the actual positions, resample uniformly, close the loop ----
    seg = np.hypot(np.diff(X), np.diff(Y))
    keep = np.concatenate([[True], seg > 1e-3])     # drop duplicate positions
    X, Y, Z, t, spd, thr, brk, gear, drs = (a[keep] for a in (X, Y, Z, t, spd, thr, brk, gear, drs))
    s = np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(X), np.diff(Y)))])
    closing = np.hypot(X[-1] - X[0], Y[-1] - Y[0])
    total = s[-1] + closing
    print(f"Lap length from positions: {total:.1f} m (closing gap {closing:.1f} m)")

    n = int(total // STEP_M)
    sd = np.linspace(0.0, total, n, endpoint=False)
    # periodic interpolation: append the first sample at the end of the lap
    def per(a, last=None):
        return np.interp(sd, np.append(s, total), np.append(a, a[0] if last is None else last))

    px, py, pz = per(X), per(Y), per(Z)
    tt = per(t, lap_time)
    sp, th, br, gr = per(spd), per(thr), per(brk), np.round(per(gear))
    dr = (per(drs) > 0.5).astype(int)

    # smooth the geometry (telemetry positions are noisy), wrap around for a closed loop
    px = gaussian_filter1d(px, 2.0, mode="wrap")
    py = gaussian_filter1d(py, 2.0, mode="wrap")
    pz = gaussian_filter1d(pz, 6.0, mode="wrap")

    # ---- curvature -> curbs (red/white kerbs where the track bends) ----
    dx = np.gradient(np.concatenate([px[-2:], px, px[:2]]))[2:-2]
    dy = np.gradient(np.concatenate([py[-2:], py, py[:2]]))[2:-2]
    ddx = np.gradient(np.concatenate([dx[-2:], dx, dx[:2]]))[2:-2]
    ddy = np.gradient(np.concatenate([dy[-2:], dy, dy[:2]]))[2:-2]
    curv = (dx * ddy - dy * ddx) / np.power(dx * dx + dy * dy, 1.5)
    curv = gaussian_filter1d(curv, 3.0, mode="wrap")  # 1/m (signed, parameterisation independent)
    curb = (np.abs(curv) > 1.0 / 220.0).astype(float)
    curb = (gaussian_filter1d(curb, 3.0, mode="wrap") > 0.05).astype(int)

    # ---- convert to OpenGL world: x = X, y = up (Z), z = -Y ; center the circuit ----
    cx, cy = (px.min() + px.max()) / 2.0, (py.min() + py.max()) / 2.0
    zmin = pz.min()
    gx = px - cx
    gy = pz - zmin
    gz = -(py - cy)

    # ---- corners from circuit info ----
    ci = session.get_circuit_info()
    corners = []
    tree = cKDTree(np.column_stack([px, py]))
    for _, c in ci.corners.iterrows():
        cxp, cyp = float(c["X"]) / 10.0, float(c["Y"]) / 10.0
        _, idx = tree.query([cxp, cyp])
        letter = str(c["Letter"]) if isinstance(c["Letter"], str) else ""
        corners.append((int(c["Number"]), letter or "-", int(idx), cxp - cx, -(cyp - cy)))
    print(f"Corners: {len(corners)}")

    # ---- terrain heightmap from track elevation (inverse distance weighting) ----
    minx, maxx = gx.min() - TERRAIN_PAD, gx.max() + TERRAIN_PAD
    minz, maxz = gz.min() - TERRAIN_PAD, gz.max() + TERRAIN_PAD
    size = max(maxx - minx, maxz - minz)           # square terrain
    midx, midz = (minx + maxx) / 2, (minz + maxz) / 2
    minx, minz = midx - size / 2, midz - size / 2

    res = TERRAIN_RES
    u = (np.arange(res) + 0.5) / res
    GX, GZ = np.meshgrid(minx + u * size, minz + u * size)   # row = z, col = x
    pts = np.column_stack([GX.ravel(), GZ.ravel()])
    ttree = cKDTree(np.column_stack([gx, gz]))
    # local elevation right next to the asphalt (few nearest samples)
    dist, idx = ttree.query(pts, k=4)
    w = 1.0 / np.maximum(dist, 1.0) ** 2
    h_local = ((w * gy[idx]).sum(1) / w.sum(1)).reshape(res, res)
    dnear = dist[:, 0].reshape(res, res)
    # smooth far field: full inverse-distance weighting over every track sample on a
    # coarse grid, upsampled (avoids the seams a k-nearest IDW produces far away)
    cres = 128
    cu = (np.arange(cres) + 0.5) / cres
    CX, CZ = np.meshgrid(minx + cu * size, minz + cu * size)
    cp = np.column_stack([CX.ravel(), CZ.ravel()])
    d2 = ((cp[:, None, 0] - gx[None, :]) ** 2 + (cp[:, None, 1] - gz[None, :]) ** 2)
    wf = 1.0 / np.maximum(d2, 1.0)
    h_far = ((wf * gy[None, :]).sum(1) / wf.sum(1)).reshape(cres, cres)
    h_far = zoom(h_far, res / cres, order=3)
    blend = np.clip((dnear - 15.0) / 120.0, 0.0, 1.0)
    h = h_local * (1 - blend) + h_far * blend

    # gentle rolling hills away from the asphalt (fade in after 40 m)
    rng = np.random.default_rng(7)
    hills = gaussian_filter(rng.standard_normal((res, res)), sigma=18, mode="wrap")
    hills = hills / np.abs(hills).max() * 6.0
    fade = np.clip((dnear - 40.0) / 150.0, 0.0, 1.0)
    h = h + hills * fade - 0.6           # keep the ground just below the track surface
    h = gaussian_filter(h, 0.8)
    hmin, hmax = float(h.min()), float(h.max())
    hn = (h - hmin) / (hmax - hmin)

    # image row 0 must be z = maxz after stbi flip -> store with z increasing upwards
    Image.fromarray(np.flipud((hn * 255).round().astype(np.uint8)), "L").save(
        os.path.join(IMG_DIR, "monza_height.png"))

    # ---- color map: grass with mowing stripes, tarmac aprons and gravel traps at corners ----
    grass = np.stack([0.20, 0.42, 0.13])
    noise = gaussian_filter(rng.standard_normal((res, res)), 2.0)
    col = grass[None, None, :] * (1.0 + 0.25 * noise[..., None])
    stripes = (np.floor((GX + GZ) / 25.0) % 2)[..., None]
    col *= 0.93 + 0.07 * stripes
    # worn, slightly drier grass right next to the track (the asphalt itself is the track mesh)
    worn = np.clip(1.0 - (dnear - 10.0) / 8.0, 0, 1)[..., None] * 0.5
    col = col * (1 - worn) + np.array([0.27, 0.36, 0.15]) * worn
    near_corner = np.zeros(res * res, bool)
    curb_idx = np.where(curb > 0)[0]
    if len(curb_idx):
        _, nid = ttree.query(pts)
        near_corner = np.isin(nid, curb_idx).reshape(res, res)
    gravel = (near_corner & (dnear > 12.0) & (dnear < 45.0))[..., None] * 1.0
    gravel = gaussian_filter(gravel[..., 0], 1.2)[..., None]
    col = col * (1 - gravel) + np.array([0.72, 0.64, 0.46]) * gravel
    col = np.clip(col, 0, 1)
    Image.fromarray(np.flipud((col * 255).astype(np.uint8)), "RGB").save(
        os.path.join(IMG_DIR, "monza_color.png"))

    # ---- write the track file ----
    out = os.path.join(DATA_DIR, "monza_track.txt")
    with open(out, "w") as f:
        f.write("# CG7 Monza track exported from FastF1 telemetry\n")
        f.write(f"EVENT {session.event['EventName'].replace(' ', '_')} {year} {sess_name}\n")
        f.write(f"LAP {driver} {lap_time:.3f} {total:.2f}\n")
        f.write(f"TERRAIN {minx:.3f} {minz:.3f} {size:.3f} {hmin:.3f} {hmax:.3f}\n")
        # official timing of the lap: sector times (timing lines) and the speed trap
        try:
            s1 = lap["Sector1Time"].total_seconds()
            s2 = lap["Sector2Time"].total_seconds()
            s3 = lap["Sector3Time"].total_seconds()
            d1 = float(np.interp(s1, tt, sd))
            d2 = float(np.interp(s1 + s2, tt, sd))
            f.write(f"SECTORS {s1:.3f} {s2:.3f} {s3:.3f} {d1:.1f} {d2:.1f}\n")
            print(f"Sectors: {s1:.3f} / {s2:.3f} / {s3:.3f} s, lines at {d1:.0f} m and {d2:.0f} m")
        except Exception as e:
            print("no sector times:", e)
        st = float(lap["SpeedST"])
        if not np.isnan(st):
            first = sd < 1000.0                      # Monza speed trap: main straight before T1
            dtrap = float(sd[first][np.argmax(sp[first])])
            f.write(f"SPEEDTRAP {st:.1f} {dtrap:.1f}\n")
            print(f"Speed trap: {st:.0f} km/h at ~{dtrap:.0f} m")
        f.write(f"POINTS {n}\n")
        f.write("# x y z dist time speed throttle brake gear curb curvature drs\n")
        for i in range(n):
            f.write(f"{gx[i]:.3f} {gy[i]:.3f} {gz[i]:.3f} {sd[i]:.2f} {tt[i]:.3f} "
                    f"{sp[i]:.1f} {th[i]:.0f} {br[i]:.2f} {int(gr[i])} {curb[i]} {curv[i]:.6f} {dr[i]}\n")
        # DRS zones = continuous runs where the flap was open on the fastest lap
        zones = []
        i = 0
        while i < n:
            if dr[i]:
                j = i
                while j + 1 < n and dr[j + 1]:
                    j += 1
                zones.append((sd[i], sd[j] + STEP_M))
                i = j + 1
            else:
                i += 1
        f.write(f"DRS {len(zones)}\n")
        f.write("# start_dist end_dist (m)\n")
        for z0, z1 in zones:
            f.write(f"{z0:.1f} {z1:.1f}\n")
        f.write(f"CORNERS {len(corners)}\n")
        f.write("# number letter index x z\n")
        for num, let, idx, x, z in corners:
            f.write(f"{num} {let} {idx} {x:.3f} {z:.3f}\n")
    print(f"Wrote {out}")
    print(f"Wrote {os.path.join(IMG_DIR, 'monza_height.png')} and monza_color.png")
    print(f"Elevation range on track: {gy.min():.2f} .. {gy.max():.2f} m")

    export_drivers(session, cx, cy, zmin)
    try:
        export_race(year, cx, cy, zmin, gx, gz, sd, total)
    except Exception as e:
        print("Race not exported (needs the race in the FastF1 cache / an F1 TV login):", e)


def export_race(year, cx, cy, zmin, gx, gz, sd, total):
    """The race of the same weekend -> data/race/:
         index.txt       race laps + every driver (grid, result, status)
         <CODE>.bin      float32 rows: t (s from lights out), x, y, z, speed, throttle, brake, gear, drs
         <CODE>.txt      driver info + every lap: end time, position, compound, pit in / out
         pitlane.txt     the real pit lane (lateral offset along the lap) and each team's box"""
    import glob
    import pandas as pd
    session = fastf1.get_session(year, "Monza", "R")
    session.load(laps=True, telemetry=True, weather=False, messages=False)
    t0 = session.session_start_time.total_seconds()       # lights out
    out_dir = os.path.join(DATA_DIR, "race")
    os.makedirs(out_dir, exist_ok=True)
    for old in glob.glob(os.path.join(out_dir, "*")):
        os.remove(old)
    laps = session.laps
    results = session.results
    n_laps = int(laps["LapNumber"].max())

    # projection onto the reference line (for the pit lane / boxes)
    tree = cKDTree(np.column_stack([gx, gz]))
    tan = np.column_stack([np.roll(gx, -1) - np.roll(gx, 1), np.roll(gz, -1) - np.roll(gz, 1)])
    tan /= np.linalg.norm(tan, axis=1)[:, None]

    def project(x, z):
        _, i = tree.query(np.column_stack([x, z]))
        d = np.column_stack([x - gx[i], z - gz[i]])
        lat = d[:, 0] * -tan[i, 1] + d[:, 1] * tan[i, 0]       # + = right of the driving direction
        dist = (sd[i] + d[:, 0] * tan[i, 0] + d[:, 1] * tan[i, 1]) % total
        return dist, lat

    pit_d, pit_l, boxes = [], [], {}
    index = []
    for _, row in results.iterrows():
        code = row["Abbreviation"]
        num = str(row["DriverNumber"])
        if num not in session.pos_data:
            continue
        pos = session.pos_data[num]
        car = session.car_data[num]
        t = pos["SessionTime"].dt.total_seconds().to_numpy() - t0
        x = pos["X"].to_numpy(float) / 10.0 - cx
        z = -(pos["Y"].to_numpy(float) / 10.0 - cy)
        y = pos["Z"].to_numpy(float) / 10.0 - zmin
        ok = ~((pos["X"] == 0) & (pos["Y"] == 0)).to_numpy()
        dl = laps.pick_drivers(code)
        last = dl["Time"].dt.total_seconds().max() - t0 if len(dl) else t[ok].max()
        ok &= (t > -12.0) & (t < last + 40.0)
        t, x, y, z = t[ok], x[ok], y[ok], z[ok]
        if len(t) < 10:
            continue
        ct = car["SessionTime"].dt.total_seconds().to_numpy() - t0
        def ch(name):
            return np.interp(t, ct, car[name].to_numpy(float))
        drs = (ch("DRS") >= 10).astype(float)
        rows = np.column_stack([t, x, y, z, ch("Speed"), ch("Throttle"), ch("Brake"), np.round(ch("nGear")), drs])
        rows.astype(np.float32).tofile(os.path.join(out_dir, f"{code}.bin"))

        name = ascii_name(row["FullName"])
        team = ascii_name(row["TeamName"])
        color = str(row["TeamColor"]) or "888888"
        grid = int(row["GridPosition"]) if not pd.isna(row["GridPosition"]) and row["GridPosition"] > 0 else 20
        fin = int(row["Position"]) if not pd.isna(row["Position"]) else 0
        with open(os.path.join(out_dir, f"{code}.txt"), "w") as f:
            f.write(f"DRIVER {code} {name} {team} {color} {grid} {fin} {ascii_name(row['Status'])} {num}\n")
            f.write(f"LAPS {len(dl)}\n# lap end_time position compound pit_in pit_out (s from lights out, -1 = none)\n")
            for _, lp in dl.iterrows():
                def ts(v):
                    return -1.0 if pd.isna(v) else v.total_seconds() - t0
                comp = str(lp["Compound"]) if isinstance(lp["Compound"], str) else "UNKNOWN"
                position = int(lp["Position"]) if not pd.isna(lp["Position"]) else 0
                f.write(f"{int(lp['LapNumber'])} {ts(lp['Time']):.3f} {position} {comp} {ts(lp['PitInTime']):.3f} {ts(lp['PitOutTime']):.3f}\n")
        index.append((grid, code, fin, row["Status"]))

        # pit stops: path through the pit lane and where the car stood (its team's box)
        for _, lp in dl[dl["PitInTime"].notna()].iterrows():
            tin = lp["PitInTime"].total_seconds() - t0
            outs = dl["PitOutTime"].dropna().dt.total_seconds().to_numpy() - t0
            outs = outs[outs > tin]
            if len(outs) == 0:
                continue
            tout = outs[0]
            m = (t > tin - 15.0) & (t < tout + 20.0)
            d, l = project(x[m], z[m])
            pit_d.append(d); pit_l.append(l)
            sp = rows[m, 4]
            still = sp < 3.0
            if still.any():
                boxes.setdefault(team, []).append((float(np.median(d[still])), float(np.median(l[still])), color))

    # pit lane profile: median lateral offset every 5 m (pit coordinate u starts 400 m before the line)
    start = total - 400.0
    d = np.concatenate(pit_d); l = np.concatenate(pit_l)
    u = (d - start) % total
    bins = np.arange(0.0, 1400.0, 5.0)
    prof = np.full(len(bins), np.nan)
    for k, b0 in enumerate(bins):
        sel = (u >= b0) & (u < b0 + 5.0)
        if sel.sum() >= 3:
            prof[k] = np.median(l[sel])
    valid = ~np.isnan(prof)
    prof = np.interp(bins, bins[valid], prof[valid])
    side = np.sign(np.median(prof[np.abs(prof) > 8.0]))
    inside = np.where(prof * side > 1.5)[0]
    k0, k1 = max(inside[0] - 4, 0), min(inside[-1] + 4, len(bins) - 1)
    prof = gaussian_filter1d(prof[k0:k1 + 1], 2.0)
    entry = (start + bins[k0]) % total
    with open(os.path.join(out_dir, "pitlane.txt"), "w") as f:
        f.write(f"PIT {entry:.1f} {len(prof) * 5.0:.1f} {side:+.0f}\n")
        f.write(f"PROFILE {len(prof)}\n")
        for k, v in enumerate(prof):
            f.write(f"{k * 5.0:.1f} {v:.2f}\n")
        f.write(f"BOXES {len(boxes)}\n# team colour u lateral\n")
        for team, v in boxes.items():
            bu = (np.median([b[0] for b in v]) - entry) % total
            bl = np.median([b[1] for b in v])
            f.write(f"{team} {v[0][2]} {bu:.1f} {bl:.2f}\n")
    index.sort()
    with open(os.path.join(out_dir, "index.txt"), "w") as f:
        f.write(f"RACE {year} {n_laps}\n")
        for grid, code, fin, status in index:
            f.write(f"{code} {grid} {fin} {ascii_name(status)}\n")
    print(f"Race: {len(index)} drivers, {n_laps} laps, pit lane from {entry:.0f} m, "
          f"{len(prof) * 5:.0f} m long, {len(boxes)} team boxes -> {out_dir}")


def ascii_name(s):
    import unicodedata
    s = unicodedata.normalize("NFKD", str(s)).encode("ascii", "ignore").decode()
    return s.replace(" ", "_") or "-"


def export_drivers(session, cx, cy, zmin):
    """Every driver's fastest lap of the session -> data/drivers/<CODE>.txt (ghost cars in the program).
    Same coordinate transform as the track, resampled every 4 m along the driver's own line."""
    import glob
    import pandas as pd
    out_dir = os.path.join(DATA_DIR, "drivers")
    os.makedirs(out_dir, exist_ok=True)
    for old in glob.glob(os.path.join(out_dir, "*.txt")):
        os.remove(old)
    results = session.results
    index = []
    for drv in sorted(session.laps["Driver"].dropna().unique()):
        try:
            lap = session.laps.pick_drivers(drv).pick_fastest()
        except Exception:
            lap = None
        if lap is None or pd.isna(lap["LapTime"]):
            continue
        try:
            tel = lap.get_telemetry()
        except Exception as e:
            print(f"  {drv}: no telemetry ({e})")
            continue
        X = tel["X"].to_numpy(float) / 10.0
        Y = tel["Y"].to_numpy(float) / 10.0
        Z = tel["Z"].to_numpy(float) / 10.0
        t = tel["Time"].dt.total_seconds().to_numpy(float)
        cols = [tel[c].to_numpy(float) for c in ("Speed", "Throttle", "Brake", "nGear")]
        drs = (tel["DRS"].to_numpy(float) >= 10).astype(float)
        arrs = [X, Y, Z, t] + cols + [drs]
        ok = ~np.isnan(np.column_stack(arrs)).any(axis=1)
        arrs = [a[ok] for a in arrs]
        seg = np.hypot(np.diff(arrs[0]), np.diff(arrs[1]))
        keep = np.concatenate([[True], seg > 1e-3])
        X, Y, Z, t, spd, thr, brk, gear, drs = [a[keep] for a in arrs]
        s = np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(X), np.diff(Y)))])
        total = s[-1] + np.hypot(X[-1] - X[0], Y[-1] - Y[0])
        lap_time = lap["LapTime"].total_seconds()
        n = int(total // STEP_M)
        sd = np.linspace(0.0, total, n, endpoint=False)

        def per(a, last=None):
            return np.interp(sd, np.append(s, total), np.append(a, a[0] if last is None else last))

        px = gaussian_filter1d(per(X), 2.0, mode="wrap")
        py = gaussian_filter1d(per(Y), 2.0, mode="wrap")
        pz = gaussian_filter1d(per(Z), 6.0, mode="wrap")
        tt = per(t, lap_time)
        rs, rth, rbr, rg, rd = per(spd), per(thr), per(brk), per(gear), per(drs)
        row = results[results["Abbreviation"] == drv]
        name = ascii_name(row["FullName"].iloc[0]) if len(row) else drv
        team = ascii_name(row["TeamName"].iloc[0]) if len(row) else "-"
        color = str(row["TeamColor"].iloc[0]) if len(row) else "888888"
        if not color or color == "nan":
            color = "888888"
        with open(os.path.join(out_dir, f"{drv}.txt"), "w") as f:
            f.write(f"DRIVER {drv} {name} {team} {color} {lap_time:.3f} {total:.2f}\n")
            try:
                f.write(f"SECTORS {lap['Sector1Time'].total_seconds():.3f} {lap['Sector2Time'].total_seconds():.3f} "
                        f"{lap['Sector3Time'].total_seconds():.3f}\n")
            except Exception:
                pass
            if not pd.isna(lap["SpeedST"]):
                f.write(f"SPEEDTRAP {float(lap['SpeedST']):.1f}\n")
            f.write(f"POINTS {n}\n# x y z dist time speed throttle brake gear drs\n")
            for i in range(n):
                f.write(f"{px[i] - cx:.3f} {pz[i] - zmin:.3f} {-(py[i] - cy):.3f} {sd[i]:.2f} {tt[i]:.3f} "
                        f"{rs[i]:.1f} {rth[i]:.0f} {rbr[i]:.2f} {int(round(rg[i]))} "
                        f"{1 if rd[i] > 0.5 else 0}\n")
        index.append((lap_time, drv))
        print(f"  {drv:3s} {name:24s} {team:22s} {lap_time:8.3f}")
    index.sort()
    with open(os.path.join(out_dir, "index.txt"), "w") as f:
        for lt, drv in index:
            f.write(f"{drv} {lt:.3f}\n")
    print(f"Wrote {len(index)} drivers to {out_dir}")


if __name__ == "__main__":
    main()
