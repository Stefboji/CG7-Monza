"""
CG7 session report: FastF1 comparison images (like f1-corner-analysis/compare.py) with YOU in them.

The program writes data/session/{summary.txt, telemetry.csv, laps.csv} and starts this script
(key I). It loads the same session (2024 Monza qualifying or race) from the FastF1 cache and saves
    speed_trace.png   your best lap vs the drivers' fastest laps, every corner marked
    corner_delta.png  time gained / lost per corner complex vs the reference driver
    leaderboard.png   (qualifying) your best lap among all 20 drivers
    race_result.png   (race) the classification with you in it
    lap_times.png     (race) your lap times vs the real drivers, pit stops and tyres
    tyre_wear.png     your tyre condition over the session, pit stops and punctures
    corners.csv       per corner numbers (braking point, minimum speed, full throttle, time)
to output/session_<date>/ and output/latest/ (+ images.txt that the program shows).

Run by hand from the CG7/CG7 folder:   python tools/session_report.py
"""
import datetime
import shutil
import sys
from pathlib import Path

import matplotlib
matplotlib.use("Agg")                       # no window, files only
import matplotlib.pyplot as plt
import numpy as np
import pandas as pd
import fastf1
import fastf1.plotting

ROOT = Path(__file__).resolve().parent.parent
SESSION_DIR = ROOT / "data" / "session"
CACHE_DIR = ROOT / "tools" / "fastf1_cache"
OUT_DIR = ROOT / "output"

# ---- corner analysis, the same method as compare.py ----
GROUP_GAP_M = 150          # corners closer than this are one complex (Monza chicanes)
BRAKE_LOOKBACK_M = 350
EXIT_LOOKAHEAD_M = 250
FULL_THROTTLE = 95
COMPOUND_COLOURS = {"SOFT": "#e8002d", "MEDIUM": "#ffd12e", "HARD": "#f0f0ec", "INTERMEDIATE": "#43b02a", "WET": "#0067ad"}


def group_corners(corners):
    groups = []
    for _, c in corners.sort_values("Distance").iterrows():
        name = f'{c["Number"]}{c["Letter"]}'
        if groups and c["Distance"] - groups[-1]["end"] < GROUP_GAP_M:
            groups[-1]["end"] = c["Distance"]
            groups[-1]["name"] += f"-{name}"
        else:
            groups.append({"name": f"T{name}", "start": c["Distance"], "end": c["Distance"]})
    return groups


def segment_windows(groups, lap_length):
    windows = []
    for i, g in enumerate(groups):
        lo = g["start"] - BRAKE_LOOKBACK_M
        hi = g["end"] + EXIT_LOOKAHEAD_M
        if i > 0:
            lo = max(lo, (groups[i - 1]["end"] + g["start"]) / 2)
        if i < len(groups) - 1:
            hi = min(hi, (g["end"] + groups[i + 1]["start"]) / 2)
        windows.append({**g, "lo": max(lo, 0), "hi": min(hi, lap_length)})
    return windows


def corner_metrics(t, w):
    seg = t[(t["Distance"] >= w["lo"]) & (t["Distance"] <= w["hi"])]
    if seg.empty:
        return None
    apex = seg.loc[seg["Speed"].idxmin()]
    before = seg[seg["Distance"] <= apex["Distance"]]
    braking = before[before["Brake"]]
    brake_dist = braking["Distance"].iloc[0] if not braking.empty else np.nan
    after = seg[(seg["Distance"] >= apex["Distance"]) & (seg["Throttle"] >= FULL_THROTTLE)]
    throttle_dist = after["Distance"].iloc[0] if not after.empty else np.nan
    t_lo = np.interp(w["lo"], t["Distance"], t["LapSeconds"])
    t_hi = np.interp(w["hi"], t["Distance"], t["LapSeconds"])
    return {"min_speed_kmh": apex["Speed"], "apex_m": apex["Distance"], "brake_point_m": brake_dist,
            "brake_before_corner_m": w["start"] - brake_dist, "full_throttle_m": throttle_dist,
            "time_s": t_hi - t_lo}


def build_table(tel, windows, ref):
    rows = []
    for w in windows:
        for d, t in tel.items():
            m = corner_metrics(t, w)
            if m:
                rows.append({"corner": w["name"], "driver": d, **m})
    df = pd.DataFrame(rows)
    ref_time = df[df["driver"] == ref].set_index("corner")["time_s"]
    df["delta_vs_ref_s"] = df["time_s"] - df["corner"].map(ref_time)
    return df


# ---- reading the program's files ----
def read_summary():
    info, results = {}, []
    for line in open(SESSION_DIR / "summary.txt"):
        p = line.split()
        if not p:
            continue
        if p[0] == "RESULT":
            results.append({"pos": int(p[1]), "code": p[2], "laps": int(p[3]), "time": float(p[4]),
                            "dnf": p[5] == "1", "you": p[6] == "1"})
        else:
            info[p[0]] = p[1:]
    return info, results


def fmt_lap(t):
    if not np.isfinite(t) or t <= 0:
        return "-"
    return f"{int(t // 60)}:{t % 60:06.3f}"


def colour(session, code, you_colour):
    if code == "YOU":
        return you_colour
    try:
        return fastf1.plotting.get_driver_color(code, session)
    except Exception:
        return "#888888"


def you_telemetry(tel, lap, track_len, ref_len):
    """your lap as a FastF1-like table: distance scaled to the reference lap's length"""
    t = tel[tel["lap"] == lap].sort_values("time")
    t = t[t["dist"].diff().fillna(1) > -1000]          # no wrap-around samples
    out = pd.DataFrame({"Distance": t["dist"].to_numpy() * ref_len / track_len,
                        "Speed": t["speed"].to_numpy(), "Throttle": t["throttle"].to_numpy(),
                        "Brake": t["brake"].to_numpy() > 0, "LapSeconds": t["time"].to_numpy()})
    return out.sort_values("Distance").drop_duplicates("Distance")


def save(fig, out, name, title, images):
    fig.tight_layout()
    fig.savefig(out / name, dpi=110)
    plt.close(fig)
    images.append((name, title))


def main():
    info, results = read_summary()
    mode = info["MODE"][0]
    year = int(info["YEAR"][0])
    track_len = float(info["TRACKLEN"][0])
    ref = info["REF"][0]
    ghosts = info.get("GHOSTS", [])
    you_colour = "#" + info["LIVERY"][0]
    laps = pd.read_csv(SESSION_DIR / "laps.csv")
    tel = pd.read_csv(SESSION_DIR / "telemetry.csv")

    fastf1.Cache.configure(cache_dir=str(CACHE_DIR))
    fastf1.Cache.offline_mode(True)                    # everything is in the cache already
    fastf1.plotting.setup_mpl(color_scheme="fastf1")
    session = fastf1.get_session(year, "Monza", "Q" if mode == "Q" else "R")
    session.load(weather=False, messages=False)
    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    out = OUT_DIR / f"session_{stamp}"
    out.mkdir(parents=True, exist_ok=True)
    images = []
    what = "Qualifying" if mode == "Q" else f"Race ({info.get('RACELAPS', ['?'])[0]} laps)"
    title0 = f"{session.event['EventName']} {year} - {what}"

    done = laps[laps["time"] > 0]
    # ---- speed trace + corner deltas (compare.py) with your best lap ----
    if not done.empty:
        best = done.loc[done["time"].idxmin()]
        drivers = [ref] + [g for g in ghosts if g != ref][:2]
        teld = {}
        for d in drivers:
            lap = session.laps.pick_drivers(d).pick_fastest()
            if lap is None or pd.isna(lap["LapTime"]):
                continue
            t = lap.get_car_data().add_distance()
            t["LapSeconds"] = t["Time"].dt.total_seconds()
            teld[d] = t
        if teld:
            refd = ref if ref in teld else list(teld)[0]
            ref_len = teld[refd]["Distance"].max()
            teld["YOU"] = you_telemetry(tel, int(best["lap"]), track_len, ref_len)
            corners = session.get_circuit_info().corners
            windows = segment_windows(group_corners(corners), min(t["Distance"].max() for t in teld.values()))
            df = build_table(teld, windows, refd)
            df.to_csv(out / "corners.csv", index=False, float_format="%.3f")

            fig, ax = plt.subplots(figsize=(14, 5.5))
            for d, t in teld.items():
                ax.plot(t["Distance"], t["Speed"], label=f"{d} {fmt_lap(t['LapSeconds'].max())}",
                        color=colour(session, d, you_colour), lw=2.2 if d == "YOU" else 1.4)
            ymin = min(t["Speed"].min() for t in teld.values()) - 15
            for _, c in corners.iterrows():
                ax.axvline(c["Distance"], ls=":", color="grey", lw=0.8)
                ax.text(c["Distance"], ymin, f'{c["Number"]}{c["Letter"]}', ha="center")
            ax.set_ylim(bottom=ymin - 10)
            ax.set_xlabel("Distance (m)"); ax.set_ylabel("Speed (km/h)")
            ax.set_title(f"{title0}: your best lap (lap {int(best['lap'])}) vs {', '.join(d for d in teld if d != 'YOU')}")
            ax.legend()
            save(fig, out, "speed_trace.png", "SPEED TRACE - YOUR BEST LAP VS THE DRIVERS", images)

            others = [d for d in teld if d != refd]
            names = list(dict.fromkeys(df["corner"]))
            x = np.arange(len(names))
            width = 0.8 / max(len(others), 1)
            fig, ax = plt.subplots(figsize=(14, 5.5))
            for i, d in enumerate(others):
                vals = df[df["driver"] == d].set_index("corner").reindex(names)["delta_vs_ref_s"]
                bars = ax.bar(x + i * width - 0.4 + width / 2, vals, width, label=d, color=colour(session, d, you_colour),
                              edgecolor="white" if d == "YOU" else None)
                if d == "YOU":
                    for bar, v in zip(bars, vals):
                        if np.isfinite(v):
                            ax.annotate(f"{v:+.2f}", (bar.get_x() + bar.get_width() / 2, v), ha="center",
                                        va="bottom" if v >= 0 else "top", fontsize=8,
                                        xytext=(0, 3 if v >= 0 else -3), textcoords="offset points")
            ax.axhline(0, color=colour(session, refd, you_colour), lw=1.2, label=f"{refd} (reference = 0)")
            ax.set_xticks(x, names)
            ax.set_ylabel(f"Time vs {refd} per corner (s)\n< 0 = faster than {refd}")
            ax.margins(y=0.15)
            ax.set_title(f"{title0}: time gained / lost per corner vs {refd}")
            ax.legend()
            save(fig, out, "corner_delta.png", f"CORNER BY CORNER - TIME VS {refd}", images)

    # ---- qualifying: your score among the drivers ----
    if mode == "Q":
        rows = []
        for d in session.laps["Driver"].dropna().unique():
            lap = session.laps.pick_drivers(d).pick_fastest()
            if lap is not None and not pd.isna(lap["LapTime"]):
                rows.append((d, lap["LapTime"].total_seconds()))
        if not done.empty:
            rows.append(("YOU", float(done["time"].min())))
        rows.sort(key=lambda r: r[1])
        pole = rows[0][1]
        fig, ax = plt.subplots(figsize=(11, 8))
        y = np.arange(len(rows))[::-1]
        for yy, (d, t) in zip(y, rows):
            ax.barh(yy, t - pole + 0.02, color=colour(session, d, you_colour), edgecolor="white" if d == "YOU" else None,
                    lw=2 if d == "YOU" else 0)
            ax.text(t - pole + 0.05, yy, f"{fmt_lap(t)}   +{t - pole:.3f}", va="center", fontsize=9,
                    fontweight="bold" if d == "YOU" else "normal")
        ax.set_yticks(y, [f"P{i + 1}  {d}" for i, (d, _) in enumerate(rows)])
        ax.set_xlabel("Gap to pole (s)")
        you = [i for i, (d, _) in enumerate(rows) if d == "YOU"]
        verdict = f"you would start P{you[0] + 1} of {len(rows)}" if you else "no complete lap yet"
        ax.set_title(f"{title0}\nyour best lap in the real qualifying order - {verdict}")
        ax.margins(x=0.25)
        save(fig, out, "leaderboard.png", f"QUALIFYING ORDER WITH YOU - {verdict.upper()}", images)

    # ---- race: classification and lap times ----
    if mode == "R" and results:
        fig, ax = plt.subplots(figsize=(9, 0.42 * len(results) + 1.6))
        ax.axis("off")
        lead = results[0]
        for i, r in enumerate(results):
            yy = len(results) - i
            gap = fmt_lap(r["time"]) if i == 0 else ("DNF" if r["dnf"] else
                  (f"+{lead['laps'] - r['laps']} LAP" if r["laps"] < lead["laps"] else f"+{r['time'] - lead['time']:.3f}"))
            ax.add_patch(plt.Rectangle((0.0, yy - 0.42), 1.0, 0.84, color="#1f4fd1" if r["you"] else "#202028",
                                       transform=ax.get_yaxis_transform()))
            ax.add_patch(plt.Rectangle((0.08, yy - 0.35), 0.012, 0.7, color=colour(session, r["code"], you_colour),
                                       transform=ax.get_yaxis_transform()))
            ax.text(0.03, yy, f"{r['pos']}", va="center", fontsize=12, color="white", transform=ax.get_yaxis_transform())
            ax.text(0.11, yy, r["code"], va="center", fontsize=12, color="white", fontweight="bold", transform=ax.get_yaxis_transform())
            ax.text(0.30, yy, f"{r['laps']} laps", va="center", fontsize=11, color="#bbbbbb", transform=ax.get_yaxis_transform())
            ax.text(0.55, yy, gap, va="center", fontsize=12, color="white", transform=ax.get_yaxis_transform())
        ax.set_ylim(0.4, len(results) + 0.6)
        you = [r for r in results if r["you"]]
        verdict = f"you finished P{you[0]['pos']} of {len(results)}" if you else ""
        ax.set_title(f"{title0}: classification - {verdict}", fontsize=13)
        save(fig, out, "race_result.png", f"RACE RESULT - {verdict.upper()}", images)

        n_laps = int(info.get("RACELAPS", ["53"])[0])
        fig, ax = plt.subplots(figsize=(14, 5.5))
        top = [r["code"] for r in results if not r["you"]][:5]
        for d in dict.fromkeys(top + [ref]):
            dl = session.laps.pick_drivers(d)
            dl = dl[dl["LapNumber"] <= n_laps]
            ax.plot(dl["LapNumber"], dl["LapTime"].dt.total_seconds(), "-o", ms=3, lw=1.2, label=d, color=colour(session, d, you_colour))
        if not done.empty:
            ax.plot(done["lap"], done["time"], "-", lw=2.5, color=you_colour, label="YOU")
            ax.scatter(done["lap"], done["time"], s=50, zorder=5, edgecolors="black",
                       c=[COMPOUND_COLOURS.get(c, "#888888") for c in done["compound"]])
            for _, l in done[done["pitted"] == 1].iterrows():
                ax.annotate("PIT", (l["lap"], l["time"]), xytext=(0, 12), textcoords="offset points", ha="center", color="white")
            for _, l in done[done["flat"] == 1].iterrows():
                ax.annotate("FLAT", (l["lap"], l["time"]), xytext=(0, -16), textcoords="offset points", ha="center", color="red")
        ax.set_xlabel("Lap"); ax.set_ylabel("Lap time (s)")
        ax.set_title(f"{title0}: your lap times (dots = your tyre compound) vs the real drivers")
        ax.legend(ncol=4)
        save(fig, out, "lap_times.png", "LAP TIMES - YOU VS THE REAL RACE", images)

    # ---- your tyres over the session ----
    if not tel.empty:
        fig, ax = plt.subplots(figsize=(14, 4.8))
        # position on the session: laps done + share of the lap (lap 1 of a race starts past the line)
        frac = tel["dist"] / track_len
        frac = frac.where(~((tel["time"] < 15.0) & (frac > 0.5)), frac - 1.0)
        x = (tel["lap"] - 1 + frac).to_numpy()
        cond = (tel["cond"] * 100).to_numpy()
        order = np.argsort(x, kind="stable")
        x, cond = x[order], cond[order]
        ax.plot(x, cond, color=you_colour, lw=2)
        # pit stops: where the condition jumps up
        for k in np.where(np.diff(cond) > 30.0)[0]:
            ax.axvline(x[k + 1], color="white", ls=":", lw=1)
            ax.text(x[k + 1], 101, "PIT", color="white", ha="center", fontsize=9)
        ax.axhline(5, color="red", ls="--", lw=1, label="puncture risk below 5 %")
        for _, l in laps[laps["flat"] == 1].iterrows():
            ax.text(l["lap"] - 0.5, 8, "PUNCTURE", color="red", ha="center", fontsize=9)
        ax.set_ylim(0, 108)
        ax.set_xlabel("Lap"); ax.set_ylabel("Average tyre condition (%)")
        ax.set_title(f"{title0}: your tyres ({info.get('PITSTOPS', ['0'])[0]} pit stops, {info.get('PUNCTURES', ['0'])[0]} punctures)")
        ax.legend(loc="upper right")
        save(fig, out, "tyre_wear.png", "YOUR TYRES OVER THE SESSION", images)

    # output/latest: replace the files (OneDrive may refuse to delete the folder itself)
    latest = OUT_DIR / "latest"
    latest.mkdir(parents=True, exist_ok=True)
    for old in latest.iterdir():
        try:
            old.unlink()
        except OSError:
            pass
    for f in out.iterdir():
        shutil.copy2(f, latest / f.name)
    with open(latest / "images.txt", "w") as f:
        for name, title in images:
            f.write(f"{name}|{title}\n")
    print(f"Saved {len(images)} images to {out}")


if __name__ == "__main__":
    sys.exit(main())
