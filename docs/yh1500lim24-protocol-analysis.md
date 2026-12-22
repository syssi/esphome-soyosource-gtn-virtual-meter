# YH1500LIM24 Protocol Analysis (Issue #284)

Device: Y&H 1500W Grid Tie Inverter Power Limiter LCD Display DC24-55V

## Frame-Typen

| Frame | Richtung | Bytes | Beschreibung |
|-------|----------|-------|--------------|
| `37:01:00:...` | `<<<` (Gerät → ESP) | 19 | Energiezähler (Total/Today), autonom alle ~36s |
| `42:05:66:...` | `<<<` (Gerät → ESP) | 247 | Statistik (Stunden/Tage/Monate), autonom alle ~36s |
| `55:01:00:...` | `>>>` (ESP → Gerät) | 12 | Status-Request vom ESP |
| `55:03:00:...` | `>>>` (ESP → Gerät) | 12 | Settings-Request vom ESP |
| `A6:00:00:91:...` | `<<<` (Gerät → ESP) | 19 | Status-Antwort auf `55:01` |
| `A6:00:00:93:...` | `<<<` (Gerät → ESP) | 19 | Settings-Antwort auf `55:01` (unregelmäßig) |

## Verhalten beim Polling (55:01)

Der ESP pollt alle **10 Sekunden** mit `55:01`. Das Gerät antwortet normalerweise mit
`A6:00:00:91` (Status), aber **alle 50 Sekunden** stattdessen mit `A6:00:00:93` (Settings):

```
08:21:39  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:21:49  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:21:59  >>> 55:01  →  <<< A6:00:00:93  (Settings)  ← alle 50s
08:22:09  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:22:19  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:22:29  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:22:39  >>> 55:01  →  <<< A6:00:00:91  (Status)
08:22:49  >>> 55:01  →  <<< A6:00:00:93  (Settings)  ← genau 50s später
08:22:59  >>> 55:01  →  <<< A6:00:00:91  (Status)
```

**Hinweis:** Da die Logs ausschließlich mit 10s-Poll-Intervall aufgenommen wurden, ist
unklar ob der Mechanismus **zeitbasiert** (~50s-Timer) oder **zählbasiert** (jeder 5.
`55:01`-Request) ist. Mit einem einzigen, konstanten Poll-Intervall ist beides
ununterscheidbar.

## Verhalten beim Settings-Request (55:03)

`55:03` wird **nicht beantwortet**. Einzeln gesendet (ohne vorheriges `55:01`) bleibt der
Request in #284 und #236 ohne Reaktion, ebenso beim Gerät aus Discussion #327.

Die vermeintliche 4-Byte-Antwort `XX:XX:16:20` ist das Ende des 19 Bytes langen
Status-Frames. Die Komponente sendet `55:03` bereits nach dem 15. Byte, deshalb trennt das
UART-Debug-Log den Frame an dieser Stelle:

```
>>> 55:01:00:00:00:00:00:00:00:00:00:FE
<<< A6:00:00:91:40:00:F8:00:DD:00:EC:64:02:A8:5F    ← Byte 0-14
>>> 55:03:00:00:00:00:00:00:00:00:00:FC
<<< 01:ED:16:20                                     ← Byte 15-18 desselben Frames
```

Settings sind ausschließlich über die `93`-Antwort auf `55:01` zu beziehen.

## A6-Frames: Byte 15–18

Die Prüfsumme in Byte 14 deckt nur Byte 1–13 ab, Byte 15–18 sind ungesichert.

| Gerät | Byte 17–18 | Byte 15–16 im Status-Frame unter Last |
|-------|------------|---------------------------------------|
| 1500 W (#284, #327) | `16:20` | AC-Leistung in W (0,90 × DC-Leistung) |
| 2000 W / 48 V (#236, GTN1) | `2B:4B` | AC-Leistung in W (~0,908 × DC-Leistung) |
| 1000 W / 24 V (#236, GTN4) | `15:20` | konstant `19:34`, **keine** Leistung |

Beispiel: 24,8 V × 22,1 A = 548,1 W DC, `01:ED` = 493 W. Das konstante Verhältnis spricht
für einen berechneten statt gemessenen Wert. Ohne DC-Strom sind die Bytes nicht
verlässlich (GTN1: `3D:31` bei 0 A).

## Settings-Frame: Byte 9–11

Ältere Modelle senden hier Netzspannung und -frequenz (`00:FA:64`), diese Modelle nicht:

| Gerät | Byte 9–11 |
|-------|-----------|
| #284, 1500 W | `19:09:24` |
| #236 GTN1, 2000 W | `19:09:24` |
| #236 GTN4, 1000 W | `18:0C:20` |
| #327, 1500 W | `1A:05:26` |
| 1500 W am OEM-Dongle (MS51 V2, Byte 8–10) | `19:08:24` |

Vermutung (unbestätigt): ein Datum aus Jahr und Monat (binär) und Tag (BCD), also z. B.
24.09.2025. Byte 11 darf beim Schreiben der Settings nicht als Netzfrequenz verwendet
werden. Der OEM-Dongle schreibt dort `00`.

## Autonome Broadcasts

Das Gerät sendet **ohne Polling** aktiv Frames:

### 37:01-Frame: Energiezähler (alle ~36s)

Layout aus Discussion #327, geprüft an den Logs aus #284 und #236 (alle Prüfsummen gültig):

| Byte | Inhalt | Kodierung |
|------|--------|-----------|
| 0–1 | Header | `37:01` |
| 2–3 | Total, ganze kWh | uint16 BE |
| 4 | Total, Zehntel | Ziffer 0–9 |
| 5 | Total, Hundertstel | Ziffer 0–9 |
| 6 | Today, ganze kWh | binär |
| 7 | Today, Nachkommaanteil | geräteabhängig, siehe unten |
| 8–13 | immer 0 | |
| 14 | Prüfsumme über Byte 1–13 | |
| 15–18 | immer 0 | |

```
37:01:00:2E:03:00:00:1F:...  → Total 46,30 kWh, Today 0,31 kWh
37:01:00:2E:03:01:00:20:...  → Total 46,31 kWh, Today 0,32 kWh
37:01:00:3C:06:07:07:45:...  → Total 60,67 kWh, Today 7,69 kWh
```

Today ist nicht einheitlich:

- **1500 W (#284, #327):** Byte 7 in 0,01 kWh.
- **GTN1 (2000 W):** Byte 7 in Wh. Bei ~498 W steigt der Wert in 36 s um 5, und Total steigt
  im selben Tagesverlauf passend von 49,25 (Today 1) auf 49,32 kWh (Today 68). Das Verhalten
  über 255 Wh ist unbekannt.
- **GTN4 (1000 W):** in allen Logs 0, auch bei ~250 W DC.

### 42:05:66-Frame: Statistik (alle ~36s, ~4s vor dem 37:01-Frame)

247 Bytes, ohne erkennbare Prüfsumme. Layout aus Discussion #327:

| Byte | Inhalt |
|------|--------|
| 0–4 | Header `42:05:66:00:AA` |
| 5–7 | Total: Hundertstel, Zehntel, ganze kWh (Ziffer 0 wird als `0A` gesendet) |
| 11 + d | Tag d, Zehntel kWh |
| 43 + m | Monat m, Zehntel kWh |
| 59 | Today, Hundertstel-Ziffer |
| 72 + 2d | Tag d, ganze kWh (uint16 BE) |
| 134 + 2m | Monat m, ganze kWh (uint16 BE) |
| 160 + 2h | Stunde h, Wh in 100-Wh-Schritten (uint16 BE) |
| 208 / 210 | Tag / Monat der Inverter-Uhr |
| 213 + h | Stunde h, 10-Wh-Ziffer |
| 239–246 | immer `06:1E:13:0A:14:01:15:3B` |

Prüfung am Log aus #284 (06.06.2026, 08:21): Die Tage 1–6 ergeben 37,1 kWh und entsprechen
dem Monatswert Juni. Die Stunden 6–8 ergeben 0,31 kWh und entsprechen Today. Um 08:22
wächst Slot 8, der Index ist also die Uhrzeit des Inverters. Diese Uhr kann falsch gehen:
GTN1 meldet im Mai den 1. März.

## Unterschied zu bisherigen Modellen

| Verhalten | Bisherige Modelle | YH1500LIM24 |
|-----------|------------------|-------------|
| Settings via `55:03` | Ja (`A6:00:00:93`, 15 Bytes) | Nein (keine Antwort) |
| Settings via `55:01` | Nein | Ja, unregelmäßig als `A6:00:00:93` |
| Autonome Broadcasts | Nein | Ja: `37:01` + `42:05:66` alle ~35s |
| Operation Mode IDs | 0=PV, 1=Battery | 1=PV, 2=Battery CP, 17=PV Limiter, 18=Battery Limiter |

## Konsequenzen für die Komponente

1. **`55:01` → `A6:00:00:93` muss akzeptiert werden** — der Code tut das bereits
   (kein `55:03` wird nach `93` gesendet).
2. **`55:03` weglassen** — `SOYOSOURCE_DISPLAY_AND_WIFI_VERSION` tut das bereits.
3. **Byte 11 der Settings nicht als Netzfrequenz zurückschreiben.**
4. **`37:01`-Frames** werden derzeit verworfen. Total ist auf allen Geräten plausibel und
   eignet sich als `total_energy`. Today erst nutzen, wenn die Skalierung je Gerät klar ist.
5. **AC-Leistung aus Byte 15–16** nur bei Endung `16:20` oder `2B:4B` und DC-Strom > 0 nutzen.

---

# GTN4 — Protokoll-Variante (2026-06-08)

Log: `GTN4.logs_as2_run.8jun26.txt` — aufgenommen mit `test.yaml` (15s-Poll-Intervall,
reines `55:01`-Polling, kein `55:03`).

## Frame-Unterschiede gegenüber YH1500LIM24

### A6-Typbyte: `0xD1`/`0xD3` statt `0x91`/`0x93`

Kein Modellunterschied, sondern der Betriebszustand: Bit 6 ist das Standby-Bit im High
Nibble (Bit 4 Battery, Bit 5 PV, Bit 6 Standby, Bit 7 Limiter). GTN4 sendet unter Last
ebenfalls `91`, der YH1500LIM24 im Standby ebenfalls `D1`.

### Frame-Ende `19:34:15:20`

Bei GTN4 sind Byte 15–18 in Settings- und fast allen Status-Frames konstant `19:34:15:20`
(einzelne Status-Frames enden auf `00:00:00:00`). Siehe "A6-Frames: Byte 15–18".

### Kein `42:05:66`-Frame

Der Statistik-Frame kommt in keinem GTN4-Log vor, auch nicht unter Last.

## Settings-Intervall

### Log 1 (15s-Poll)

`D3` an Poll 3 (09:10:49) und Poll 22 (09:15:34) — Abstand: **19 Polls = 285s**.

Beide `D3`-Antworten kommen **8–13 Sekunden nach einem `37:01`-Broadcast**:
```
37:01 @ 09:10:39  →  D3 @ 09:10:49  (Poll 3,  +10s nach 37:01)
37:01 @ 09:15:26  →  D3 @ 09:15:34  (Poll 22, +8s  nach 37:01)
```
Zwischen den beiden D3-auslösenden `37:01`-Frames liegen **8 × 36s = 288s** —
fast exakt das beobachtete 285s-Intervall.

### Log 2 (21s-Poll, 2026-06-08)

`D3`-Antworten an Polls: 14, 29, 30, 41, 42, 51, 53, 54 (aus 59 Polls).

**Zählbasiertes N=19 ist falsifiziert**: Die Poll-Abstände zwischen D3-Ereignissen
betragen 15, 12, 10 und 2 Polls — nicht konsistent 19.

**Einfaches Zeitmodell (~285s) passt ebenfalls nicht**: Abstände in Sekunden
sind 315s, 252s, 210s, 42s — zu unregelmäßig.

### Keine Korrelation mit 37:01

Eine frühere Fassung vermutete, dass `37:01` die `D3`-Antworten auslöst (Abstand ≤ 28 s).
Das ist nicht haltbar: Bei 36 s Periode liegt fast jede Antwort in diesem Fenster. Über
alle Logs reichen die Abstände der Settings-Frames von 1,4 bis 32,8 s, und die der
Status-Frames streuen genauso.

Wonach das Gerät zwischen Status und Settings wählt, ist offen. Auch der 50s-Takt beim
YH1500LIM24 ist nur mit zwei Settings-Frames bei konstantem 10s-Polling belegt.

## 37:01-Frame

Erscheint alle **36s**. Der Inhalt ist während der Aufnahme konstant, weil das Gerät im
Standby nichts einspeist:

```
37:01:00:69:04:08:00:00:00:00:00:00:00:00:89:00:00:00:00  → Total 105,48 kWh
```

## Zusammenfassung der Unterschiede

| Merkmal | YH1500LIM24 | GTN4 |
|---------|-------------|------|
| Modellbyte (Settings, Byte 5) | `D7` (1500 W) | `D2` (1000 W) |
| A6-Frame-Länge | 19 Bytes | 19 Bytes |
| A6-Frame-Ende (Byte 17–18) | `16:20` | `15:20` |
| AC-Leistung in Byte 15–16 | Ja | Nein |
| `42:05:66`-Frame | Ja | Nein |
| `37:01` Today | 0,01 kWh | immer 0 |

## Log-Quellen

- [Discussion #327](https://github.com/syssi/esphome-soyosource-gtn-virtual-meter/discussions/327) — Layout der `37:01`- und `42:05:66`-Frames (mad00ness)
- `GTN.1.*` und `GTN.4.*` — Logs vom Mai 2026 aus issue #236
- `yh1500lim24_debug.log` — Hauptlog mit aktivem Polling (issue #284, Kommentar v. 2026-06-06)
- `test_syssi.log` — Passiver Empfang ohne Polling, belegt 37s-Periodizität der `37:01`-Frames
- `test2_syssi.log` — Experiment mit manuellen Button-Requests für `55:01` und `55:03`
- `GTN4.logs_as2_run.8jun26.txt` — GTN4, 15s-Poll-Intervall, 2026-06-08
- `GTN4.logs_as2_run.8jun26.20.min.v2.txt` — GTN4, 21s-Poll-Intervall, 20 Minuten, 2026-06-08
