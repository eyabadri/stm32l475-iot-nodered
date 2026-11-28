#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Lecture de la base SQLite sensors.db et trace des capteurs en fonction du temps.

Usage :
    python plot_sensors.py                     # toutes les donnees
    python plot_sensors.py --last 5            # dernieres 5 minutes de mesure
    python plot_sensors.py --count 50          # 50 derniers enregistrements
    python plot_sensors.py --from "2026-10-18 15:00" --to "2026-10-18 16:00"
    python plot_sensors.py --table             # affichage texte console uniquement
"""
import sys
import sqlite3
import argparse
from datetime import datetime, timedelta, timezone

# Compatibilite console Windows (cp1252 / utf-8)
if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

try:
    import matplotlib
    matplotlib.use('TkAgg')
except Exception:
    pass
import matplotlib.pyplot as plt
import matplotlib.dates as mdates

import os

# Base alimentee en direct par Node-RED ; a defaut, copie livree a cote du script.
NODERED_DB = r"C:\Users\ayaba\sensors.db"
LOCAL_DB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sensors.db")
DB_PATH = NODERED_DB if os.path.exists(NODERED_DB) else LOCAL_DB


def fetch_data(db_path, last_minutes=None, count=None, dt_from=None, dt_to=None):
    conn = sqlite3.connect(db_path)
    cursor = conn.cursor()

    if count:
        cursor.execute(
            "SELECT timestamp, temperature, humidite, pression "
            "FROM measurements ORDER BY id DESC LIMIT ?",
            (count,)
        )
        rows = cursor.fetchall()
        rows.reverse()
    elif last_minutes:
        cursor.execute("SELECT MAX(timestamp) FROM measurements")
        max_ts = cursor.fetchone()[0]
        if max_ts:
            ref_dt = datetime.strptime(max_ts, "%Y-%m-%d %H:%M:%S")
        else:
            ref_dt = datetime.now()
        
        since = (ref_dt - timedelta(minutes=last_minutes)).strftime("%Y-%m-%d %H:%M:%S")
        cursor.execute(
            "SELECT timestamp, temperature, humidite, pression "
            "FROM measurements WHERE timestamp >= ? ORDER BY timestamp",
            (since,)
        )
        rows = cursor.fetchall()
    elif dt_from and dt_to:
        cursor.execute(
            "SELECT timestamp, temperature, humidite, pression "
            "FROM measurements WHERE timestamp BETWEEN ? AND ? ORDER BY timestamp",
            (dt_from, dt_to)
        )
        rows = cursor.fetchall()
    else:
        cursor.execute(
            "SELECT timestamp, temperature, humidite, pression "
            "FROM measurements ORDER BY timestamp"
        )
        rows = cursor.fetchall()

    conn.close()
    return rows


def plot(rows):
    if not rows:
        print("[!] Aucune donnee trouvee pour ces criteres.")
        return

    timestamps = [datetime.strptime(r[0], "%Y-%m-%d %H:%M:%S") for r in rows]
    temp = [r[1] for r in rows]
    hum  = [r[2] for r in rows]
    pres = [r[3] for r in rows]

    fig, axes = plt.subplots(3, 1, figsize=(11, 7), sharex=True)
    fig.suptitle(
        f"Capteurs STM32L475 - {len(rows)} mesures\n"
        f"Du {timestamps[0].strftime('%Y-%m-%d %H:%M:%S')} au {timestamps[-1].strftime('%H:%M:%S')}",
        fontsize=12, fontweight="bold"
    )

    # --- Temperature ---
    axes[0].plot(timestamps, temp, color="#e74c3c", linewidth=1.5, label="Temp (C)")
    axes[0].set_ylabel("Temperature (C)", fontweight="bold")
    axes[0].grid(True, linestyle="--", alpha=0.5)
    axes[0].fill_between(timestamps, temp, alpha=0.15, color="#e74c3c")
    axes[0].legend(loc="upper right")

    # --- Humidite ---
    axes[1].plot(timestamps, hum, color="#3498db", linewidth=1.5, label="Hum (%)")
    axes[1].set_ylabel("Humidite (%)", fontweight="bold")
    axes[1].grid(True, linestyle="--", alpha=0.5)
    axes[1].fill_between(timestamps, hum, alpha=0.15, color="#3498db")
    axes[1].legend(loc="upper right")

    # --- Pression ---
    axes[2].plot(timestamps, pres, color="#2ecc71", linewidth=1.5, label="Pres (hPa)")
    axes[2].set_ylabel("Pression (hPa)", fontweight="bold")
    axes[2].grid(True, linestyle="--", alpha=0.5)
    axes[2].fill_between(timestamps, pres, alpha=0.15, color="#2ecc71")
    axes[2].legend(loc="upper right")

    # Axe X : format horaire
    axes[2].set_xlabel("Heure", fontweight="bold")
    axes[2].xaxis.set_major_formatter(mdates.DateFormatter("%H:%M:%S"))
    fig.autofmt_xdate(rotation=30)

    plt.tight_layout()
    plt.show()


def print_table(rows, limit=20):
    """Affichage textuel des dernieres mesures."""
    if not rows:
        print("[!] Aucune donnee a afficher.")
        return
    print(f"\n{'#':>5}  {'Horodatage':>20}  {'T (C)':>8}  {'H (%)':>8}  {'P (hPa)':>10}")
    print("-" * 60)
    start_idx = max(1, len(rows) - limit + 1)
    for i, r in enumerate(rows[-limit:], start=start_idx):
        print(f"{i:>5}  {r[0]:>20}  {r[1]:>8.2f}  {r[2]:>8.2f}  {r[3]:>10.1f}")
    print(f"\nTotal selectionne : {len(rows)} enregistrements.\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Visualiser les donnees capteurs STM32")
    parser.add_argument("--last", type=int, help="Dernieres N minutes par rapport a la derniere mesure")
    parser.add_argument("--count", type=int, help="Derniers N enregistrements")
    parser.add_argument("--from", dest="dt_from", help="Date debut (YYYY-MM-DD HH:MM)")
    parser.add_argument("--to", dest="dt_to", help="Date fin (YYYY-MM-DD HH:MM)")
    parser.add_argument("--table", action="store_true", help="Afficher en mode texte uniquement")
    parser.add_argument("--db", default=DB_PATH, help="Chemin de la base SQLite (defaut : %(default)s)")
    args = parser.parse_args()

    rows = fetch_data(args.db, last_minutes=args.last, count=args.count, dt_from=args.dt_from, dt_to=args.dt_to)

    print_table(rows)

    if not args.table:
        plot(rows)
