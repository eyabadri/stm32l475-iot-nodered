# Analyse réseau avec Wireshark
## Projet Réseaux Locaux (RL) — Télémétrie IoT STM32L475
**Auteurs :** Eya Badri, Sabrine Masmoudi, Sarra Mihoub (3GE)

Objectif : observer sur le réseau les trames réellement échangées entre la carte et le broker (ARP, TCP, MQTT), vérifier qu'elles correspondent au code du firmware, et mesurer le délai aller-retour, le débit et l'overhead des protocoles. Comptez environ 30 minutes, carte branchée.

---

### 1. Préparation (une seule fois)

1. Installer **Wireshark** depuis le site officiel `wireshark.org`, en cochant **Npcap** pendant l'installation.
2. Démarrer Mosquitto et Node-RED comme d'habitude, et noter :
   - l'IP du PC (`ipconfig`), par exemple `192.168.1.218` ;
   - l'IP de la carte (console série, ligne `WiFi: board IP = ...`), par exemple `192.168.1.215`.

> Sous Windows, la carte Wi-Fi du PC capture en mode normal (pas en mode moniteur). Wireshark affiche donc les trames sous forme **Ethernet II** : l'en-tête 802.11 n'est pas visible. Seul le trafic qui arrive au PC ou qui en part est capturé, ce qui suffit ici puisque la carte parle au broker installé sur le PC.

---

### 2. Capture

1. Dans Wireshark, double-cliquer sur l'interface **Wi-Fi**.
2. Appuyer sur le bouton **RESET** (noir) de la carte pour capturer toute la séquence de démarrage.
3. Laisser tourner **2 minutes**.
4. **Test de reconnexion** : arrêter Mosquitto (`net stop mosquitto`), attendre 15 s, puis le relancer (`net start mosquitto`).
5. **Test du Last Will** : débrancher la carte et attendre 2 minutes.
6. Arrêter la capture puis l'enregistrer : *File → Save As → `capture_stm32_mqtt.pcapng`* (à mettre dans ce dossier).

---

### 3. Ce qu'il faut observer et capturer (captures d'écran pour le rapport)

Enregistrer chaque capture d'écran dans `Cahier_des_Charges_LaTeX/figures/` sous le nom indiqué : le chapitre « Analyse réseau » du rapport les intègre automatiquement (sinon un cadre « Capture à insérer » apparaît à leur place).

| # | Filtre d'affichage | Ce qu'on doit voir | Nom du fichier |
|---|--------------------|--------------------|----------------|
| 1 | `arp` | La carte demande « Who has 192.168.1.218 ? » et le PC répond avec son adresse MAC | `fig12_1_arp.png` |
| 2 | `tcp.port == 1883 && tcp.flags.syn == 1` | Poignée de main TCP en 3 temps : **SYN** (carte), **SYN-ACK** (PC), **ACK** (carte) | `fig12_2_handshake.png` |
| 3 | `mqtt.msgtype == 1` | Trame **CONNECT** déroulée : *Protocol Name* MQTT, *Version* 4, *Connect Flags* 0x26 (Will Retain, Will Flag, Clean Session), *Keep Alive* 60, *Client ID* `stm32l475`, *Will Topic* `/etat`, *Will Message* `offline`. **Afficher aussi le panneau hexadécimal** et le comparer au tableau du rapport | `fig12_3_connect.png` |
| 4 | `mqtt.msgtype == 2` | **CONNACK** `20 02 00 00` (code retour 0 = accepté) | (même capture ou à part) |
| 5 | `mqtt.msgtype == 3` | Les **PUBLISH** sur `/temperature`, `/humidite`, `/pression`, toutes les secondes, et `/etat` = `online` avec *Retain* à 1 | `fig12_4_publish.png` |
| 6 | `tcp.flags.reset == 1 \|\| tcp.flags.fin == 1` | Fermeture de la connexion quand Mosquitto est arrêté, puis nouveau SYN environ 5 s plus tard (reconnexion automatique) | `fig12_5_reconnexion.png` |
| 7 | `mqtt.topic == "/etat"` | Après avoir débranché la carte, le **broker** publie lui-même `offline` vers Node-RED (Last Will), environ 90 s plus tard (1,5 × KeepAlive) | `fig12_6_lwt.png` |

---

### 4. Mesures à relever (à reporter dans le tableau « Mesures relevées dans Wireshark » du rapport)

1. **Délai aller-retour (RTT) TCP** : filtre `ip.src == <IP_carte> && tcp.analysis.ack_rtt`, puis *Statistics → TCP Stream Graphs → Round Trip Time*. Relever la valeur moyenne et la valeur maximale.
2. **Débit** : *Statistics → Conversations → onglet IPv4*, ligne carte ↔ PC. Relever les octets et la durée, puis calculer le débit moyen en bit/s.
3. **Taille des trames** : cliquer sur un PUBLISH `/temperature`. Relever *Frame length* (taille sur le fil), la longueur TCP et la longueur MQTT, puis comparer au calcul théorique (section 5).
4. **Régularité** : *Statistics → I/O Graphs*, filtre `mqtt.msgtype == 3`, intervalle de 1 s. La courbe doit être plate (3 PUBLISH par seconde), sauf pendant la coupure. Capture d'écran : `fig12_7_io_graph.png`.
5. Optionnel, pour montrer l'absence de chiffrement : avec `mosquitto_auth.conf` et l'authentification activée dans le firmware, la trame CONNECT laisse voir **l'identifiant et le mot de passe en clair**. C'est l'argument pour passer à TLS (port 8883).

---

### 5. Rappel : overhead théorique d'un PUBLISH

Exemple de la trame PUBLISH `/temperature` = `28.81` :

| Couche | En-tête | Taille cumulée |
|--------|---------|----------------|
| Donnée utile | — | 5 o |
| MQTT (en-tête fixe 2 o + longueur du topic 2 o + topic 12 o) | 16 o | 21 o |
| TCP (sans options) | 20 o | 41 o |
| IPv4 | 20 o | 61 o |
| Ethernet II, tel que vu par Wireshark | 14 o | 75 o |
| 802.11 réel (MAC 24 o + LLC/SNAP 8 o + FCS 4 o, à la place d'Ethernet) | 36 o | 97 o (+16 o CCMP avec WPA2) |

Rendement de la trame Ethernet : 5 / 75 ≈ **6,7 %**. Les en-têtes TCP/IP dominent largement. C'est le prix d'utiliser TCP pour de très petits messages, et c'est ce qui justifie de regrouper les trois grandeurs dans un seul message (par exemple en JSON) dans une évolution future.

Le script `3_Base_Donnees_et_Scripts_Python/analyse_reseau.py` refait ce calcul pour les 3 PUBLISH par seconde. Il estime aussi le taux de réception de bout en bout à partir de la base SQLite :
```powershell
python analyse_reseau.py
```
