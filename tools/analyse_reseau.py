#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Analyse de la qualite de la liaison a partir de la base SQLite.

La carte publie un enregistrement complet (T, H, P) toutes les secondes.
En reperant les "trous" dans la serie des horodatages de chaque session, on
estime le nombre de mesures perdues et le taux de reception de bout en bout
(Wi-Fi + TCP + MQTT + Node-RED + SQLite).

Le script calcule aussi le debit theorique genere par la carte, couche par
couche (MQTT, TCP, IP, 802.11).

Usage :
    python analyse_reseau.py                   # base par defaut
    python analyse_reseau.py --db sensors.db   # autre base
    python analyse_reseau.py --plot            # histogramme des intervalles
"""
import os
import sys
import sqlite3
import argparse
from collections import Counter
from datetime import datetime

if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

NODERED_DB = r"C:\Users\ayaba\sensors.db"
LOCAL_DB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sensors.db")
DEFAULT_DB = NODERED_DB if os.path.exists(NODERED_DB) else LOCAL_DB

PERIODE_S = 1.0          # periode de publication de la carte
SEUIL_SESSION_S = 60     # au-dela, on considere que c'est une nouvelle session
SEUIL_PERTE_S = 2        # intervalle > 2 s : au moins une mesure manquante


def charger(db):
    conn = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    rows = conn.execute("SELECT timestamp FROM measurements ORDER BY id").fetchall()
    conn.close()
    return [datetime.strptime(r[0], "%Y-%m-%d %H:%M:%S") for r in rows]


def sessions(ts):
    """Decoupe la serie en sessions separees par plus de SEUIL_SESSION_S."""
    out, cur = [], [ts[0]]
    for a, b in zip(ts, ts[1:]):
        if (b - a).total_seconds() > SEUIL_SESSION_S:
            out.append(cur)
            cur = []
        cur.append(b)
    out.append(cur)
    return out


def debit_theorique():
    """Octets par seconde generes par les 3 PUBLISH, couche par couche."""
    topics = [("/temperature", "28.81"), ("/humidite", "53.21"), ("/pression", "1015.2")]
    mqtt = sum(2 + 2 + len(t) + len(p) for t, p in topics)   # en-tete fixe + topic + payload
    tcp = mqtt + 3 * 20          # en-tete TCP sans options, un segment par PUBLISH
    ip = tcp + 3 * 20            # en-tete IPv4
    llc = ip + 3 * 8             # LLC/SNAP
    wifi = llc + 3 * (24 + 4)    # en-tete MAC 802.11 + FCS (sans chiffrement CCMP : +16)
    utile = sum(len(p) for _, p in topics)
    print("\n=== Debit genere par la carte (3 PUBLISH par seconde) ===")
    print(f"  Donnees utiles (valeurs)      : {utile:4d} o/s")
    print(f"  Trames MQTT                   : {mqtt:4d} o/s")
    print(f"  + TCP (20 o par segment)      : {tcp:4d} o/s")
    print(f"  + IPv4 (20 o par paquet)      : {ip:4d} o/s")
    print(f"  + LLC/SNAP + MAC 802.11 + FCS : {wifi:4d} o/s  = {wifi * 8 / 1000:.2f} kbit/s")
    print(f"  Rendement (utile / trame Wi-Fi): {100 * utile / wifi:.1f} %")
    print("  (hors ACK TCP du broker, ACK 802.11 et chiffrement WPA2 CCMP)")


def main():
    ap = argparse.ArgumentParser(description="Qualite de la liaison carte -> base")
    ap.add_argument("--db", default=DEFAULT_DB, help="base SQLite (defaut : %(default)s)")
    ap.add_argument("--plot", action="store_true", help="tracer l'histogramme des intervalles")
    args = ap.parse_args()

    ts = charger(args.db)
    if len(ts) < 2:
        print("[!] Pas assez de mesures.")
        return
    print(f"Base : {args.db}  -  {len(ts)} enregistrements\n")

    # La periode reelle de la carte est estimee sur les intervalles normaux
    # (<= 2 s) ; les pertes sont comptees uniquement dans les trous (> 2 s) :
    # un trou de d secondes contient environ d / periode - 1 mesures perdues.
    print(f"{'Session':<8}{'Debut':>21}{'Duree':>10}{'Recus':>8}{'Periode':>9}"
          f"{'Coupures':>10}{'Perdues':>9}{'Reception':>11}{'Max trou':>10}")
    print("-" * 96)
    tot_recus = tot_perdues = 0
    tous_dt = []
    for i, s in enumerate(sessions(ts), 1):
        if len(s) < 10:
            continue                      # session trop courte (essai isole)
        duree = (s[-1] - s[0]).total_seconds()
        dts = [(b - a).total_seconds() for a, b in zip(s, s[1:])]
        tous_dt += dts
        normaux = [d for d in dts if d <= SEUIL_PERTE_S]
        periode = sum(normaux) / len(normaux) if normaux else PERIODE_S
        trous = [d for d in dts if d > SEUIL_PERTE_S]
        perdues = sum(max(0, round(d / periode) - 1) for d in trous)
        tot_recus += len(s)
        tot_perdues += perdues
        print(f"{i:<8}{s[0].strftime('%Y-%m-%d %H:%M:%S'):>21}{duree / 60:>8.1f} m"
              f"{len(s):>8}{periode:>7.2f} s{len(trous):>10}{perdues:>9}"
              f"{100 * len(s) / (len(s) + perdues):>10.2f}%{max(dts):>8.0f} s")
    print("-" * 96)
    if tot_recus:
        print(f"{'Total':<39}{tot_recus:>8}{'':>9}{'':>10}{tot_perdues:>9}"
              f"{100 * tot_recus / (tot_recus + tot_perdues):>10.2f}%")

    hist = Counter(int(d) for d in tous_dt)
    print("\nIntervalles entre deux enregistrements (horodatage a la seconde) :")
    for k in sorted(hist)[:6]:
        print(f"  {k:>3} s : {hist[k]:6d}  ({100 * hist[k] / len(tous_dt):5.1f} %)")
    moy = sum(tous_dt) / len(tous_dt)
    print(f"  Periode moyenne : {moy:.2f} s (consigne {PERIODE_S:.0f} s)")
    print("  Note : les intervalles de 0 s et 2 s viennent de l'arrondi a la seconde de")
    print("  l'horodatage ; seuls les intervalles > 2 s traduisent une perte de donnees.")

    debit_theorique()

    if args.plot:
        import matplotlib.pyplot as plt
        ks = sorted(k for k in hist if k <= 10)
        plt.bar([str(k) for k in ks], [hist[k] for k in ks], color="#3498db")
        plt.yscale("log")
        plt.xlabel("Intervalle entre deux enregistrements (s)")
        plt.ylabel("Nombre (echelle log)")
        plt.title("Regularite de la reception des mesures")
        plt.tight_layout()
        plt.show()


if __name__ == "__main__":
    main()
