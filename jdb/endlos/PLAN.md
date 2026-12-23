# Umsetzungsplan: 10.000 Endlos-Aufgaben – 3D-Grundlage in jdBasic

Dec 8, 2026 · @Atomi

## Ziel und Umfang

Am Sonntagabend läuft ein 3D-Kern in jdBasic, in dem eine neue Endlos-Aufgabe nur noch ein Datensatz ist. Der Kern heißt im Plan `endlos`.

Das Wochenende gilt als geschafft, wenn alle elf Punkte stimmen:

- [ ] Eine Figur läuft über eine Fläche und zielt mit der Bildmitte.
- [ ] Zwei Ansichten sind umschaltbar: eine mit sichtbarem Arbeiter, eine nur mit dem Werkzeug im Bild.
- [ ] Ein Mengenfeld hält die Aufgabe als Zahl pro Zelle und ist in 3D sichtbar.
- [ ] Ein Werkzeug nimmt am Zielpunkt Menge aus dem Feld oder legt sie ab.
- [ ] Feste Depots aus dem Datensatz sind die einzigen Endpunkte: dort wird Menge zu Geld, und Geld kauft Upgrades.
- [ ] Der Spieler baut Sammler, Bänder, Sortierer und Verdichter frei auf einem Raster, dreht sie und reißt sie wieder ab.
- [ ] Eine so gebaute Kette fördert ohne Spieler bis in ein Depot.
- [ ] Der Fortschritt zählt bis 100 % und beendet das Spiel.
- [ ] Zwei Datensätze laufen mit demselben Code: einer im Modus „leeren“, einer im Modus „füllen“.
- [ ] Jede Änderung am Spielzustand läuft als Befehl mit Spielerindex durch eine einzige Stelle.
- [ ] Die Prüfungen aus dem Abschnitt Prüfschleife laufen ohne Fenster durch.

Nicht Teil des Wochenendes sind Koop, fahrende Roboter, das Einsortieren auf feste Plätze wie in der Bibliothek, fertige Grafik, Balancing und die endgültige Spielidee. Koop ist im Gerüst vorbereitet, aber nicht gebaut. Die beiden Datensätze sind Prüfmaterial, keine Produkte.

## Annahmen und Phase 0

Der Plan beruht auf der Sprachreferenz `languages.md`, nicht auf ausgeführtem Code. Jede Annahme unten wird in Phase 0 geprüft, bevor eine Zeile des Kerns entsteht.

| Annahme | Prüfung in Phase 0 | Wenn sie nicht stimmt |
| --- | --- | --- |
| Die Sitzung läuft im jdBasic-Repo, der MCP-Server und die Skills sind da | `jdb_eval` mit `PRINT SUM(IOTA(20))` gibt 210; die Skills `jdbwrite`, `jdbeyes`, `jdtrakr` und `jdbbuild` sind gelistet | Atomi fragen. Ohne MCP wird in `doc/signatures.md` und `doc/languages.md` nachgeschlagen |
| Der Build hat 3D und Physik | `OS.FEATURE("OPENGL")` und `OS.FEATURE("JOLT")` geben `TRUE`, getrennt geprüft in der MCP-VM und in `build/jdBasic.exe`: der Standard-Build von `jdbbuild` enthält beide Flags nicht | die installierte Fassung unter `D:/usr/bin/jdbasic/current` nehmen oder mit `jdbbuild` und den Zusatzflags `OPENGL JOLT` bauen. Ganz ohne JOLT: Figur als eigene Positionsrechnung, Depot als Abstandsprüfung |
| Bilder entstehen ohne Fenster | `SCENE.SNAPSHOT` schreibt ein PNG eines Würfels an einen absoluten Pfad, Opus sieht es mit Read an | Bilder über ein Fenster und `GL.SAVE_SCREENSHOT` nach dem Skill `jdbeyes` |
| Die Bibliothek ist erreichbar | `IMPORT TESTKIT, PLAYTEST, SCHEMA` läuft | `JDBASIC_PATH` auf den `lib/`-Ordner setzen |
| Eingaben lassen sich einspielen | `TAPE.BOT`, `TAPE.KEY`, `TAPE.FRAME` laufen ohne Fenster | Integrationstests entfallen, Logiktests bleiben |
| Tickets sind erreichbar | `/api/me` von jdTrakr antwortet mit dem Schlüssel aus `JDTRAKR_API` oder `~/.jdtrakr_key`; Epic #1545 und die Tickets #1546 bis #1559 im Projekt `jd3d` sind da | Phasen nur über Commits und `OFFEN.md` verfolgen |
| Der Zweig ist da | `git branch --list feat/endlos` nennt ihn; die Sitzung arbeitet auf diesem Zweig | `git switch feat/endlos` |
| Einzelspieler, interpretiert | keine Prüfung nötig | – |

Phase 0 endet mit einer Datei `UMGEBUNG.md`: jdBasic-Version, die Liste der Features mit `TRUE` oder `FALSE` und das Ergebnis jeder Zeile dieser Tabelle.

## Werkzeuge: MCP und Skills

Opus schlägt die Sprache über den jdBasic-MCP-Server nach und arbeitet nach den Skills des Repos. Die Referenz wird nicht kopiert und nicht von vorn bis hinten gelesen.

| MCP-Werkzeug | Wofür im Kern | Worauf zu achten ist |
| --- | --- | --- |
| `jdb_doc` | gibt es den Befehl, wie heißen und in welcher Reihenfolge stehen seine Parameter | den vollen Namen fragen, etwa `SCENE.PICK`: es kommen höchstens 8 Treffer, und ein halber Name trifft das Falsche |
| `jdb_eval` | einen Einzeiler in der dauerhaften VM ausprobieren: Reihenfolge der Argumente, Indexbasis, Form des Ergebnisses | 30 Sekunden Zeitgrenze je Aufruf; keine Fensterschleife darin starten |
| `jdb_check` | Lint ohne Ausführen | vor jeder Übergabe einer Datei |
| `jdb_load`, `jdb_status`, `jdb_resume`, `jdb_recompile` | ein Skript im Hintergrund laufen lassen, an `STOP` anhalten und `FUNC`-Körper im Lauf tauschen | zum Abstimmen von Sicht und Steuerung am laufenden Fenster |
| `jdb_run_native` | eine Kommandozeile mit Exit-Code | der Testlauf `tests/run_all.jdb` als eigener Prozess und der Versuch mit `-c` |

Dazu kommt `doc/signatures.md` mit der Signatur jedes dokumentierten Befehls. Ein Name, der dort fehlt, existiert nicht.

| Skill | Rolle am Wochenende |
| --- | --- |
| `jdbwrite` | wird vor der ersten Zeile jdBasic gelesen und gilt für jede weitere |
| `jdbeyes` | Bild erzeugen und mit Read ansehen. Die Hände, also Maus und Tasten über das FFI, nur dort, wo `TAPE` nicht hinreicht: sie übernehmen den echten Mauszeiger und werden vorher angesagt |
| `jdtrakr` | jede Phase ist ein Ticket unter Epic #1545 im Projekt `jd3d`, bearbeitet als Kaiku |
| `jdbbuild` | nur, wenn dem Build ein Flag fehlt. Änderungen an `.jdb`-Dateien brauchen keinen Build |
| `jdbrelease` | am Wochenende gar nicht |

Vier Regeln aus `jdbwrite` ändern den Entwurf selbst:

- **Code ist englisch.** Bezeichner und Kommentare sind englisch, und das gilt hier auch für die Schlüssel der Datensätze und die Namen der Befehle. Deutsch bleiben nur Texte, die der Spieler liest.
- **Erst das Idiom, dann die Schleife.** Werkzeug, Bänder und Fortschritt werden mit Array-Operationen geschrieben. Eine `FOR`-Schleife ist der Ausweichweg.
- **Nichts raten.** Jeder Befehl wird vor dem ersten Gebrauch mit `jdb_doc` geprüft und mit `jdb_eval` ausprobiert.
- **Kommentare nur für das Nichtoffensichtliche.** Keine Fehlergeschichten, keine Projektnamen.

Tickets laufen so: Die Tickets stehen schon im Projekt `jd3d` unter Epic #1545, je Phase eines mit der Abnahme als Kriterien (Phase 0 = #1546 bis Phase 13 = #1559), jedes blockiert vom vorigen. Wird eine Phase ohne Fenster vorgezogen, löst Opus die Blockade mit `/api/dep/del` und sagt es im Ticket. Opus holt das nächste Ticket, setzt es auf `doing`, kommentiert das Ergebnis und schiebt es auf `review`. Auf `done` setzt es Atomi. Offene Fragen an Atomi werden eigene Tickets mit ihm als Zuständigem.

## Architektur

Der Kern besteht aus dreizehn Modulen, von denen acht ohne 3D auskommen und deshalb ohne Fenster testbar sind. Jedes Modul ist eine Datei, die mit `EXPORT MODULE NAME` beginnt und im Ordner `modules/` neben `main.jdb` liegt.

```text
jdb/endlos/           Ordner im jdBasic-Repo, auf dem Zweig feat/endlos
  main.jdb            Start: Aufgabe laden, Schleife starten
  PLAN.md             dieser Plan als Markdown
  UMGEBUNG.md         Ergebnis von Phase 0
  OFFEN.md            Lücken und Messwerte
  modules/            die dreizehn Module
  tasks/              ein JSON je Aufgabe
  tests/              Logiktests, Bot-Läufe, Referenzbilder
```

| Modul | Aufgabe | Braucht 3D | Hängt ab von |
| --- | --- | --- | --- |
| `EKTASK` | Aufgaben-Datensatz laden und prüfen | nein | `SCHEMA` |
| `EKFIELD` | Mengenfeld: Ist, Soll, Werkzeug anwenden, Fortschritt | nein | – |
| `EKECON` | Inventar je Spieler, gemeinsames Geld, Upgrades | nein | `EKTASK` |
| `EKFAB` | Fabrik: Sammler, Bänder, Sortierer, Verdichter als Mengenfluss | nein | `EKFIELD` |
| `EKBUILD` | Bauraster: belegte Zellen, Gültigkeit, Drehung, Bandstränge, Kosten | nein | `EKFAB`, `EKECON` |
| `EKCMD` | Befehle: die einzige Stelle, die Spielzustand ändert | nein | alle Zustandsmodule |
| `EKSAVE` | Spielstand als JSON schreiben und lesen | nein | alle Zustandsmodule |
| `EKINPUT` | Tasten und Maus in Befehle übersetzen | nein | `EKCMD` |
| `EKWALK` | Figur je Spieler, Arbeiter-Modell, Werkzeug-Modell, zwei Kameras | ja | `PHYSICS`, `SCENE` |
| `EKVIEW` | Feld als Höhenfläche; Bauteile, Stückgut und Bauvorschau als Instanzen | ja | `EKFIELD`, `EKFAB`, `EKBUILD` |
| `EKDEPOT` | feste Abgabezonen als Sensoren | ja | `EKECON`, `PHYSICS` |
| `EKHUD` | Anzeige über `"label"`-Knoten | ja | `SCENE` |
| `EKLOOP` | feste Schrittfolge je Bild | ja | alle |

Das Präfix `EK` steht für Endlos-Kern. Es verhindert, dass eine lokale Datei ein Bibliotheksmodul gleichen Namens verdeckt.

### Fabrik: Bänder und Maschinen

`EKFAB` rechnet einen Mengenfluss zwischen Stationen, keine einzelnen Objekte. Jede Station hat einen Eingangspuffer, einen Ausgangspuffer, eine Rate und eine Funktion für einen Zeitschritt. Eine neue Maschinenart ist ein neuer Zweig plus Daten.

| Station | Was sie tut | Woher sie kommt | Kennzahlen im Datensatz |
| --- | --- | --- | --- |
| Sammler | nimmt im Umkreis Menge aus dem Feld | vom Spieler gebaut | Radius, Rate |
| Band | bewegt Menge von einer Station zur nächsten | vom Spieler gebaut | Tempo, Menge je Segment |
| Sortierer | lenkt einen Filterstoff auf den Seitenausgang, den Rest geradeaus | vom Spieler gebaut | Rate, Filterstoff |
| Verdichter | macht aus N Einheiten eines Stoffs eine Einheit eines wertvolleren | vom Spieler gebaut | Verhältnis, Rate |
| Depot | fester Endpunkt, zahlt den Wert des Stoffs aus | aus dem Datensatz, nicht baubar | Ort, Größe der Zone |

Ein Band ist ein Schieberegister: ein Array mit der Menge je Segment und ein zweites mit dem Stoff. Ein Schritt schiebt alles um ein Segment weiter, wofür die Referenz `SHIFT` nennt. Nimmt die Zielstation nichts mehr an, bleibt das Band stehen, und der Rückstau entsteht von selbst.

Das sichtbare Stückgut auf den Bändern ist eine Ableitung dieses Arrays: ein Mesh mit `"instances"`, also ein Zeichenaufruf für alle Bänder zusammen.

### Bauen

Alle Fabrikteile außer den Depots stehen frei und werden vom Spieler gebaut. `EKBUILD` führt dafür ein Bauraster mit Zellen von 1 m über den ganzen Boden, unabhängig von den Zellen des Mengenfelds.

- Jedes Bauteil hat eine Grundfläche in Rasterzellen, eine Drehung in vier Schritten von 90 Grad und je eine Eingangs- und Ausgangsseite.
- Ein Band wird Zelle für Zelle gesetzt oder als Linie gezogen. Zusammenhängende Stücke bilden einen Strang, den `EKFAB` als ein Schieberegister rechnet. Abreißen in der Mitte teilt den Strang.
- Verbunden wird von selbst: Liegt vor einer Ausgangsseite ein Bandanfang oder eine Eingangsseite, fließt die Menge dorthin.
- Bauen kostet den Preis aus dem Datensatz, Abreißen erstattet einen Anteil.
- Steuerung: `B` schaltet den Baumodus, Zifferntasten wählen das Bauteil, `R` dreht, die linke Maustaste setzt, `X` reißt am Zielpunkt ab.
- Die Vorschau ist ein Bauteil als Instanz an der anvisierten Rasterzelle, gefärbt nach gültig oder ungültig.

### Zwei Ansichten

`EKWALK` kennt zwei Ansichten derselben Figur, umschaltbar mit `V`.

| Ansicht | Kamera | Was man sieht |
| --- | --- | --- |
| Arbeiter | hinter und über der Schulter | das Arbeiter-Modell mit dem Werkzeug in der Hand |
| Werkzeug | auf Augenhöhe | nur das Werkzeug-Modell vor der Kamera, der Arbeiter ist ausgeblendet |

Gezielt wird in beiden Ansichten mit der Bildmitte. Am Wochenende bestehen Arbeiter und Werkzeug aus Grundformen; welche Modelle eine Aufgabe zeigt, steht später im Datensatz.

### Vorbereitung auf Koop

Koop wird nicht gebaut, aber vier Festlegungen halten den Weg frei:

1. Jeder Spielerzustand hängt an einem Spielerindex: Position, Blick, Inventar, Werkzeug, Ansicht. Lokal gibt es nur den Index 0. Feld, Fabrik und Geld gehören der Welt.
2. Spielzustand ändert sich nur durch sechs Befehle: `walk`, `use_tool`, `deliver`, `buy`, `build` und `remove`. Jeder Befehl trägt Spielerindex und Bildnummer. `EKINPUT` erzeugt sie, `EKCMD` wendet sie an.
3. Die Welt rechnet mit festem Schritt und Zufall nur aus `RNG.NEW(seed)`. Gleiche Befehle ergeben dieselbe Welt, also muss ein Mitspieler später nur Befehle schicken.
4. Jeder Spieler hat ein sichtbares Arbeiter-Modell. Ein Mitspieler ist damit nur ein weiterer Eintrag in der Spielerliste.

### Vorbereitung auf Godot

Eine Godot-Fassung wird nicht gebaut, weil ihr die Übergabe ganzer Arrays an Godot fehlt: Etappe E3 der Einbettung ist offen. Ohne sie müsste jede Instanz einzeln durch `GDX.CALL`, was bei zehntausenden Instanzen nicht trägt.

Gedacht ist Godot als zweite Fassung der sechs Module, die eine Engine berühren: `EKINPUT`, `EKWALK`, `EKVIEW`, `EKDEPOT`, `EKHUD` und `EKLOOP`. Die sieben übrigen Module laufen dort unverändert als Skript.

| Seite | Was sie beiträgt |
| --- | --- |
| jdBasic | Spielzustand, Regeln, Fabrik und die Modellierung in Code |
| Godot | Mausfang, Oberfläche, Figurensteuerung, Ton, Export, Netzwerk |
| Verloren ginge | der Toon-Look des `SCENE`-Renderers (als Shader nachzubauen) und die Prüfung über `TAPE`, `SCENE.SNAPSHOT` und `PLAYTEST` |

Drei Festlegungen halten den Weg frei:

1. Kein Handle aus `SCENE` oder `PHYSICS` verlässt die sechs Engine-Module. Die Zustandsmodule kennen nur Zahlen, Arrays und Maps.
2. `EKVIEW` arbeitet in zwei Hälften. Die erste rechnet reine Darstellungsdaten: neun Zahlen und eine Farbe je Instanz, Ecken und Indizes je Geometrie. Erst die zweite reicht sie an `SCENE` weiter. Die erste Hälfte passt später ebenso auf ein MultiMesh und ein ArrayMesh in Godot.
3. Arbeiter, Werkzeuge und Maschinen entstehen als Code, nicht als Dateien aus einem Editor. So wandert ein Modell mit, wohin der Kern geht.

### Regeln für den ganzen Kern

Fünf Regeln halten den Kern wiederverwendbar:

1. Zustand und Regeln stehen in den Modulen ohne 3D. Die 3D-Module lesen diesen Zustand und zeichnen ihn, sie entscheiden nichts.
2. Eine Aufgabe ändert nie Code, nur ihren Datensatz. Braucht eine Idee eine Sonderregel, kommt sie als benannter Zweig in `EKFIELD` und wird im Datensatz eingeschaltet.
3. Die Schleife läuft immer in einem `TAPE`-Modus mit festem Schritt von 1/60 Sekunde. Im Spiel zeichnet sie auf, im Test spielt sie ab. So ist jeder Lauf wiederholbar.
4. Nur `EKCMD` ändert Spielzustand, und nur `EKINPUT` liest Tasten und Maus.
5. Die sieben Zustandsmodule `EKTASK`, `EKFIELD`, `EKECON`, `EKFAB`, `EKBUILD`, `EKCMD` und `EKSAVE` rufen nichts aus `SCENE`, `PHYSICS`, `TAPE`, `GFX` oder `GL` auf.

Die Schrittfolge je Bild in `EKLOOP`: Eingabe über `TAPE.FRAME()`, `EKINPUT` erzeugt Befehle, `EKCMD` wendet sie an, `PHYSICS.STEP()`, Fabrik, Wirtschaft, Sicht aktualisieren, zeichnen.

## Aufgaben-Datensatz

Eine Aufgabe ist eine JSON-Datei in `tasks/` mit neun Blöcken, dazu Kennung und Titel. Alle Schlüssel und Kennungen sind englisch. `EKTASK` prüft die Datei beim Laden gegen ein Schema und nennt bei einem Fehler Block und Feld.

| Block | Inhalt | Pflicht |
| --- | --- | --- |
| `mode` | `"clear"` für Leeren oder `"fill"` für Füllen | ja |
| `field` | Zellen, Zellgröße in Metern, Gesamtmenge, Verteilung, Startwert für den Zufall | ja |
| `materials` | Kennung, Wert je Einheit, Farbe, Anteil am Feld | ja, mindestens einer |
| `tool` | Startwerkzeug: Radius, Rate je Sekunde, Fassungsvermögen | ja |
| `depots` | feste Endpunkte: Ort und Größe der Zone | ja, mindestens eines |
| `parts` | Katalog des Baubaren: Art, Preis, Grundfläche, Kennzahlen, Freischaltung | nein |
| `upgrades` | Preis, Voraussetzung, Wirkung als Liste von Pfad und neuem Wert | nein |
| `prebuilt` | schon gebaute Teile für Tests und Einstiege: Bauteil, Rasterzelle, Drehung | nein |
| `rule` | Name einer Sonderregel, etwa eine versteckte Zelle | nein |

```json
{
  "id": "check-a",
  "title": "Prüfaufgabe A: Staubfläche leeren",
  "mode": "clear",
  "field": {"cells": [128, 128], "cell_size": 0.25, "total": 200000, "distribution": "noise", "seed": 1},
  "materials": [
    {"id": "dust",   "value": 0.01, "color": [190, 180, 160], "share": 0.9},
    {"id": "pebble", "value": 0.05, "color": [110, 110, 120], "share": 0.1},
    {"id": "bale",   "value": 2.0,  "color": [150, 140, 120], "share": 0}
  ],
  "tool": {"name": "Zahnbürste", "radius": 0.15, "rate": 5, "capacity": 50},
  "depots": [
    {"id": "depot", "position": [2, 0, 2], "size": [3, 2, 3]}
  ],
  "parts": [
    {"id": "collector", "kind": "collector", "price": 150, "footprint": [2, 2], "radius": 2, "rate": 40, "unlock": "up-collector"},
    {"id": "belt",      "kind": "belt",      "price": 2,   "footprint": [1, 1], "speed": 1.0, "unlock": "up-collector"},
    {"id": "sorter",    "kind": "sorter",    "price": 400, "footprint": [2, 1], "rate": 60, "filter": "pebble", "unlock": "up-sorter"},
    {"id": "press",     "kind": "compactor", "price": 900, "footprint": [2, 2], "input": "dust", "output": "bale", "ratio": 100, "rate": 60, "unlock": "up-press"}
  ],
  "refund": 0.5,
  "upgrades": [
    {"id": "up-broom",     "price": 20,  "sets": {"tool.radius": 0.6, "tool.rate": 40, "tool.capacity": 400}},
    {"id": "up-collector", "price": 150, "requires": "up-broom"},
    {"id": "up-sorter",    "price": 400, "requires": "up-collector"},
    {"id": "up-press",     "price": 900, "requires": "up-sorter"}
  ]
}
```

Das Feld führt zwei Arrays gleicher Form: `amount` für den Ist-Stand und `target` für das Ziel. Im Modus `"clear"` beginnt `amount` mit der Verteilung und `target` ist null, im Modus `"fill"` umgekehrt. Ein Werkzeug bewegt `amount` im Umkreis höchstens um Rate mal Zeitschritt auf `target` zu. Damit ist Füllen derselbe Code mit umgekehrtem Vorzeichen.

Der Fortschritt ist 1 minus die Summe der Abstände zwischen `amount` und `target`, geteilt durch dieselbe Summe beim Start. Bei 1 endet die Aufgabe.

Das Feld selbst kennt nur eine Menge je Zelle. Was ein Werkzeug oder Sammler aufnimmt, teilt sich nach `share` auf die Stoffe auf, und erst der Sortierer trennt sie wieder.

Der Datensatz nennt keine Standorte für Bänder und Maschinen, denn die setzt der Spieler. Nur `prebuilt` kann Teile vorab platzieren, und auch das läuft über denselben Befehl `build` wie eine Eingabe des Spielers.

## Phasenplan

Vierzehn Phasen in fester Reihenfolge, jede endet mit einer prüfbaren Abnahme und einem Commit. Samstag reicht bis Phase 7, Sonntag bis Phase 13.

| Nr. | Phase | Was entsteht | Abnahme |
| --- | --- | --- | --- |
| 0 | Umgebung | `UMGEBUNG.md`; die Tickets unter Epic #1545 sind geprüft | jede Zeile der Annahmen-Tabelle hat ein Ergebnis |
| 1 | Gerüst, Schleife, Befehle | Ordner, `main.jdb`, `EKLOOP` mit `TAPE.FRAME()`, `EKINPUT`, `EKCMD`, Boden, Licht, Kamera | 60 Bilder im Bot-Modus laufen durch, ein Schnappschuss zeigt den Boden, `SCENE.STATS` meldet keine Warnung; das Befehlsprotokoll eines Laufs ergibt neu angewendet denselben Zustand |
| 2 | Figur und zwei Ansichten | `EKWALK`: `PHYSICS.FIGURE` je Spieler, Arbeiter-Modell, Werkzeug-Modell, Umschalten | Bot hält 120 Bilder die Vorwärtstaste bei 3 m/s: die Figur steht 6 m weiter, Abweichung unter 0,1 m; je Ansicht ein Schnappschuss, einer zeigt den Arbeiter, einer nur das Werkzeug; ein zweiter Spieler-Eintrag steht als Arbeiter im Bild |
| 3 | Mengenfeld | `EKFIELD` ohne 3D | Logiktests: Summe gleich Gesamtmenge, bewegte Menge gleich Abnahme der Summe, nie über `target` hinaus, gleicher Startwert ergibt gleiches Feld |
| 4 | Feld sichtbar | `EKVIEW`: Höhenfläche aus `amount`, neu geschrieben nur nach Änderung | zwei Schnappschüsse vor und nach 600 Werkzeugschritten unterscheiden sich, die Zeichenzeit bleibt im Budget |
| 5 | Werkzeug und Zielen | `SCENE.PICK` in Bildmitte, Treffpunkt auf Zelle umrechnen, Befehl `use_tool`, Inventar | Bot hält 300 Bilder die Maustaste: Inventar und Abnahme des Feldes stimmen überein und überschreiten das Fassungsvermögen nicht |
| 6 | Depot, Wirtschaft, Anzeige | `EKDEPOT` als Sensorzone, `EKECON`, `EKHUD` | Bot läuft ins Depot: Inventar null, Geld gleich Menge mal Wert; nach dem Kauf von `up-broom` ist der Radius 0,6 |
| 7 | Datensatz | `EKTASK` mit Schema, Prüfaufgabe A nur aus JSON | drei absichtlich kaputte Dateien nennen je das fehlerhafte Feld; in `modules/` steht keine Kennung eines Stoffs mehr |
| 8 | Fabrik als Logik | `EKFAB`: Stationen, Bandstränge, Rückstau | Logiktests: nichts geht verloren (Feld, Puffer, Bänder und Depot ergeben zusammen die Startmenge), ein volles Ziel staut bis zum Sammler zurück, der Seitenausgang des Sortierers führt nur den Filterstoff |
| 9 | Bauraster als Logik | `EKBUILD`, Befehle `build` und `remove` | Logiktests: Bauen auf belegter Zelle wird abgelehnt; zehn Bandstücke in Reihe bilden einen Strang, Abreißen in der Mitte ergibt zwei; ein Ausgang vor einem Bandanfang verbindet sich; Geld sinkt beim Bauen um den Preis und steigt beim Abreißen um den Erstattungsanteil |
| 10 | Baumodus sichtbar | Vorschau, Setzen, Drehen, Abreißen; Bauteile und Stückgut als Instanzen | Bot baut allein über Tasten und Maus die Kette Sammler, Band, Sortierer, Verdichter bis zum Depot; danach steigt das Geld ohne weitere Eingabe; höchstens 30 Zeichenaufrufe |
| 11 | Modus Füllen | Prüfaufgabe B mit `"mode": "fill"` | läuft bis 100 % mit denselben Modulen; außerhalb von `EKFIELD` fragt kein Code den Modus ab |
| 12 | Ende, Speichern, Gesamtlauf | `EKSAVE` mit gebauten Teilen, Ende bei 100 %, `tasks/check-mini.json` mit 2.000 Einheiten | ein Bot-Plan bringt die Mini-Aufgabe ohne Fenster auf 100 %; Speichern bei 50 %, Laden und Weiterlaufen endet im selben Zustand wie der Lauf ohne Unterbrechung |
| 13 | Abschluss | `README.md` mit „Neue Aufgabe anlegen“, `OFFEN.md` aufgeräumt | `jdb_check` ohne Befund auf jeder Datei; in den sieben Zustandsmodulen steht kein Aufruf aus SCENE, PHYSICS, TAPE, GFX oder GL; ein Versuch mit `-c` ist gemacht und sein Ergebnis notiert |

Wird die Zeit knapp, entfällt zuerst das Speichern aus Phase 12, dann Phase 11. Die Phasen 8 bis 10 entfallen nicht, denn sie tragen die Fabrik. Tests entfallen nie: eine Phase ohne grüne Abnahme gilt als nicht begonnen.

Die Phasen 3, 7, 8 und 9 brauchen kein Fenster und dürfen vorgezogen werden, wenn eine 3D-Phase an einer offenen Frage hängt.

Nach jeder dieser vier Phasen wird das neue Zustandsmodul einmal mit `-c` übersetzt und das Ergebnis in `OFFEN.md` notiert. Ein roter Versuch hält die Phase nicht auf, er fällt nur nicht erst in Phase 13 auf.

## Prüfschleife

Opus prüft jede Phase selbst, ohne Fenster und ohne Atomi, auf drei Ebenen. Die Referenz liefert dafür alle Bausteine.

| Ebene | Werkzeug | Was sie beweist |
| --- | --- | --- |
| Logik | Modul `TESTKIT`: Zusicherungen, Suiten, Exit-Code ungleich null bei Fehler | Feld, Wirtschaft, Fabrik und Datensatz rechnen richtig |
| Ablauf | `TAPE.BOT` mit `TAPE.KEY`, `TAPE.MOUSE`, `TAPE.BUTTON`; Modul `PLAYTEST` für Tastenpläne, beobachtete Werte und Budgets auf `SCENE.STATS` | Figur, Werkzeug, Depot und Kette greifen ineinander |
| Bild | `SCENE.SNAPSHOT` schreibt ein PNG ohne Fenster, `SCENE.COMPARE` vergleicht zwei Bilder, `SCENE.SHEET` zeigt acht Ansichten | die Szene sieht aus wie gemeint |

Der Ablauf nach jeder Änderung:

1. `jdb_check` auf jede geänderte Datei.
2. `tests/run_all.jdb` als eigenen Prozess über `jdb_run_native` starten. Es führt erst die Logiktests aus, dann die Bot-Läufe; ein Exit-Code ungleich null heißt rot.
3. Bei einer 3D-Phase einen Schnappschuss mit absolutem Pfad nach `tests/out/` schreiben und mit Read ansehen.
4. Ist das Bild richtig, wird es Referenzbild in `tests/ref/`. Spätere Läufe vergleichen dagegen mit einer Toleranz.
5. `SCENE.STATS` prüfen: `"warning_count"` ist null, `"draw_calls"` und `"cpu_ms"` liegen im Budget.
6. Das Ergebnis als Kommentar ins Ticket der Phase schreiben und das Ticket auf `review` schieben.

Drei Dinge machen die Läufe wiederholbar, und alle drei gehören von Phase 1 an in den Kern:

- Die Zeit kommt nur aus `TAPE.FRAME()`, das die Szenenuhr auf Bildnummer mal Schritt setzt.
- `PHYSICS.STEP()` ohne Argument folgt dieser Uhr.
- Zufall kommt nur aus `RNG.NEW(seed)`, nie aus `RND`.

Dazu kommt das Befehlsprotokoll: Weil nur `EKCMD` den Zustand ändert, lässt sich jeder Lauf auch ohne Tasten und Maus allein aus seinen Befehlen wiederholen. Logiktests für Bauen und Fabrik rufen `EKCMD` direkt auf.

Die Budgets für das Wochenende: höchstens 30 Zeichenaufrufe und 8 ms `"cpu_ms"` je Bild bei einem Feld von 128 × 128 Zellen. Reißt eine Phase das Budget, wird gemessen und in `OFFEN.md` notiert, nicht auf Verdacht umgebaut.

## Fallstricke aus der Sprachreferenz

Sechzehn Stellen der Referenz entscheiden über den Entwurf. Sie stammen aus den Abschnitten zu Arrays, `SCENE`, `PHYSICS`, `TAPE`, `IMPORT` und `-c`.

| Thema | Was die Referenz sagt | Folge für den Kern |
| --- | --- | --- |
| Körper | höchstens 16.384 Körper in der Welt | nie ein Körper je Einheit; Mengen bleiben Zahlen |
| Instanzen | 9 Zahlen je Instanz, höchstens 1.000.000 je Mesh, Dreiecke mal Instanzen höchstens 50.000.000 | Stückgut als ein Mesh; Instanzen tragen nur Lage und Farbton, kein eigenes Bild |
| Geometrie | höchstens 4.000.000 Ecken; `"positions"` mit gleicher Eckenzahl verschiebt nur, andere Zahl leert Normalen und Indizes | Höhenfläche mit fester Eckenzahl anlegen und nur `"positions"` neu schreiben |
| Boden | `"plane"` liegt in der x-y-Ebene und zeigt nach +z; eine `"mesh"`-Form hält nur von der Vorderseite | Boden als statischer Körper mit Form `"box"` |
| Kamera | sie blickt entlang ihrer eigenen −z-Achse; Euler-Winkel drehen erst um x, dann y, dann z | Drehen an einem Gruppenknoten, Neigen an der Kamera darunter |
| Figur | sie führt die Position ihres Knotens und lässt die Drehung in Ruhe; die Position ist der Punkt unter den Füßen | Kamera auf Augenhöhe über dem Knoten; Blickrichtung rechnet der Kern |
| Physikschritt | `PHYSICS.STEP()` folgt der Szenenuhr und macht höchstens 240 Schritte je Aufruf | Uhr nur über `TAPE.FRAME()` stellen |
| TAPE | ein Modus setzt die Uhr auf 0; ohne Modus ist `TAPE.FRAME()` ein Fehler; Texteingabe, Mausrad und Tastenwiederholung werden nicht aufgezeichnet | Schleife immer im Modus; kein Mausrad: Bauteile wählt man mit Zifferntasten |
| Zonen | ein Sensor bemerkt dynamische und kinematische Körper und Figuren, keine statischen; `PHYSICS.STEP` im Handler ist ein Fehler | Depot erkennt die Figur direkt; Handler setzen nur Zustand |
| Ereignisse | Fensterereignisse und `ON "PHYSICS.ENTER" CALL handler@` stehen in der Referenz in zwei Schreibweisen; film.jdb nutzt auch für Fensterereignisse die Form mit CALL | überall die Form mit CALL und ein Handler mit einem VARIANT-Parameter, wie in film.jdb |
| Picking | ohne Breite und Höhe nimmt `SCENE.PICK` das GL-Fenster und ist ohne Fenster ein Fehler | im Test immer Breite und Höhe mitgeben |
| Beschriftung | ein `"label"` braucht `jdbasic_default.ttf` neben dem Programm, sonst zeichnet es nichts und warnt nur in `SCENE.STATS` | Warnungen in jedem Bot-Lauf prüfen |
| Reduktionen | `MAX(a, b)` ist kein Maximum zweier Werte; Reduktionen nehmen ein Array | für zwei Werte `MAX([a, b])` |
| Zufall | `RND()` kann genau 1,0 liefern und teilt einen Generator je Prozess | nur `RNG.NEW(seed)` mit `RNG.INT` und `RNG.FILL` |
| Module | eine lokale Datei verdeckt ein Bibliotheksmodul gleichen Namens; gesucht wird im Ordner des Skripts und in `modules/` | Präfix `EK`; nie ein Modul `STATS`, `RAND` oder `POOL` nennen |
| `-c` | jede Variable, jeder Parameter und jede Rückgabe braucht `AS`; `GROUPBY` und `JSON.STRINGIFY$` auf einem TYPE werden abgelehnt; Szenenobjekte gehören einem Thread | von Anfang an typisiert schreiben; Zustand in Maps und Arrays; keine Szenenaufrufe aus `ASYNC` |

Zwei Punkte des Entwurfs sind weder durch die Referenz noch durch vorhandenen Code gedeckt und werden in der genannten Phase zuerst im Kleinen ausprobiert:

- **Mausblick, Phase 2:** In der Referenz steht kein Befehl, der die Maus fängt oder relative Bewegung liefert. Der Entwurf dreht deshalb mit Tasten und zusätzlich mit gezogener rechter Maustaste über `ON "MOUSEMOVE"`.
- **Anzeige, Phase 6:** `"label"`-Knoten als Kinder der Kamera sollen die Anzeige bilden. Ob das sauber vor der Szene steht, zeigt der erste Schnappschuss. Ein Anhaltspunkt für die Größe: `film.jdb` zeigt Text der Größe 0,132 aus 9 m Abstand bei 30 Grad Blickwinkel.

### Fallstricke aus dem Skill jdbwrite und dem MCP

Zehn weitere Fallen stehen nicht in der Referenz, sondern in den Skills. Sie treffen den Kern an den genannten Stellen.

| Thema | Was gilt | Wo es den Kern trifft |
| --- | --- | --- |
| Kopie | `b = a` teilt das Array, erst `a + 0` erzwingt eine eigene Kopie | Startstand des Feldes, `amount` gegen `target`, Spielstand |
| Reservierte Namen | Schlüsselwörter wie `CLS`, `STEP`, `LINE`, `ON`, `STOP`, `USE` und Befehlsnamen wie `TICK`, `VAL`, `LEN`, `SUM`, `MIN`, `MAX`, `PLACE`, `SORT`, `MAP` sind als eigene Namen tabu; Groß- und Kleinschreibung zählt nicht | naheliegende Namen wie `step`, `line`, `place` und `map` umbenennen, etwa `stepNo`, `lineSeg`, `cellAt` |
| IOTA | zählt ab 1, `IOTA(n, 0)` ab 0 | Zellindizes des Feldes und der Bänder |
| Zeichenketten | `MID$` und `INSTR` zählen ab 0, `INSTR` gibt -1, wenn nichts gefunden ist | Pfade wie `tool.radius` zerlegen |
| APPEND | ist eine Funktion: `arr = APPEND(arr, v)` | Befehlsprotokoll, Liste der Bauteile |
| Kurzschluss | `ANDALSO` und `ORELSE` statt `AND` und `OR`, wenn die rechte Seite scheitern kann | Prüfungen auf optionale Felder |
| Fehlende Werte | `TYPEOF(v) = "NONE"` und `obj{"key"} ?? ""` | optionale Blöcke des Datensatzes |
| Zeit | `TICK()` zählt Millisekunden, `TIMER` nur ganze Sekunden | Messungen; die Spielzeit kommt ohnehin aus `TAPE.FRAME()` |
| MCP-VM | sie läuft mit `D:/usr/bin/jdbasic/current/jdBasic.exe` (eine Verknüpfung auf den installierten Versionsordner), ihr Arbeitsverzeichnis ist aber das Repo `D:/usr/dev/cc`; sie zeigt den installierten Stand, nicht `build/` | Bilder mit absolutem Pfad schreiben; Module unter `jdb/endlos/modules/` findet `IMPORT` vom Repo aus nicht, also laufen Tests als Skript über `jdb_run_native` |
| Fensterbild | `GL.SAVE_SCREENSHOT` vor `GL.FLIP`; ein schwarzes Bild heißt fast immer: nach dem Flip aufgenommen | Bilder aus dem laufenden Fenster |

## Vorlagen aus dem Film Door 24

Drei Dateien des Films zeigen in laufendem Code fast jedes Muster, das der Kern für 3D braucht. Sie liegen im jdBasic-Repo beim Film unter `jdb/films/advent/` und in den Modulordnern, die dessen `run.bat` nennt. Sie werden gelesen, nicht kopiert.

| Muster | Wo | Wofür im Kern |
| --- | --- | --- |
| Instanzen-Pool: alle Instanzen sammeln, mit `GRADE` nach Art ordnen, je Art ein Mesh | `city.jdb`: `Kind`, `Put`, `Flush` | Bauteile, Stückgut und Bauvorschau in `EKVIEW` |
| Neun Spalten je Instanz aus neun Arrays in einem Zug | `lights.jdb`: `Rows9` | Instanzen, die sich jedes Bild bewegen |
| Höhenfläche als eine Geometrie: Ecken über `FLATTEN(TRANSPOSE(STACK(0, x, h, z)))`, Indizes aus `IOTA` | `city.jdb`: `SnowSheet` | das Mengenfeld in `EKVIEW` |
| Zellenweise Auswahl: `IIF(feld <= grenze, 1, 0)` und Zeilen über ein Index-Array holen | `city.jdb`: `Flush`, `Sift` | Werkzeug und Sammler auf dem Feld ohne Schleife |
| Eigene Geometrie mit Farben je Ecke | `lights.jdb`: `MeshBegin`, `Tube`, `Ball`, `MeshEnd` | Arbeiter, Werkzeuge und Maschinen als Code |
| Formen aus wenigen Zahlen | `city.jdb`: `SCENE.MODEL` mit `"lathe"`, `"extrude"`, `"sweep"` | Gehäuse, Rohre, Rollen |
| Aufbau einmal, Bewegung je Bild: `BUILD` gibt eine Map mit Handles und Arrays zurück, `FRAME` schreibt nur Eigenschaften | `city.jdb`, `lights.jdb` | Aufbau jedes 3D-Moduls |
| Bilder ohne Fenster samt Messwerten | `film.jdb`: Modus `STILLS`, `NoteStats` | Prüfschleife und Budgets |
| Ereignisse und Zielen | `film.jdb`: `HandleKey`, `HandleMouse`, `TouchDoor` | `EKINPUT` und das Werkzeug |
| Toon-Material mit Schattenfarbe und Umrisslinie | `city.jdb`: `BUILD` | einheitlicher Look aller Spiele |

Zwei frühere Fragen des Entwurfs beantwortet dieser Code. Die Höhenfläche entsteht nach dem Muster von `SnowSheet`; zu messen bleibt nur, wie teuer das Neuschreiben nach jeder Änderung ist. Vergleiche zwischen Array und Zahl rechnen zellenweise, wie `IIF(tw_tint = c, 1, 0)` zeigt, also wird das Werkzeug gleich mit Array-Operationen geschrieben, wie `jdbwrite` es verlangt.

Die Zufallshelfer `Roll`, `Scatter` und `Dice` des Films sind für das Aussehen zulässig. Für Spielzustand bleibt es bei `RNG.NEW(seed)`.

## Später

Zehn Themen gehören bewusst nicht ins Wochenende. Die Reihenfolge ist ein Vorschlag nach Nutzen für die ersten Spiele.

1. **Weitere Bauteile:** Weiche, Zusammenführung, Lager und Hebeband. Jedes ist ein neuer Zweig in `EKFAB` plus ein Eintrag im Katalog.
2. **Fahrende Roboter:** Sammler, die sich über das Feld bewegen.
3. **Mausfang:** Ein Befehl, der die Maus im Fenster hält und relative Bewegung liefert, wäre eine Erweiterung des Interpreters und damit Atomis Entscheidung. Eine Godot-Fassung brächte ihn mit.
4. **Koop:** über `NET.*`. Spielerindex und Befehle sind vorbereitet; es fehlen Übertragung, ein Gastgeber, der die Befehle ordnet, und der Abgleich bei Abweichung.
5. **Godot-Fassung:** die sechs Engine-Module ein zweites Mal, diesmal auf `GDX.*`. Voraussetzung ist Etappe E3 der Einbettung, die Übergabe ganzer Arrays; danach folgen ein MultiMesh je Art, ein ArrayMesh je Geometrie und der Toon-Look als Shader.
6. **Graben in die Tiefe:** `SCENE.MODEL` mit `"field"` oder `"voxels"` baut eine Form aus einem Gitter von bis zu 16.000.000 Zahlen.
7. **Höhenfläche in Kacheln:** erst, wenn die Messung aus Phase 4 das Budget reißt.
8. **Einsortieren auf feste Plätze:** das dritte Grundmuster neben Leeren und Füllen.
9. **Ton, Modelle, Partikel:** ausgearbeitete Modelle für Arbeiter, Werkzeuge und Maschinen nach dem Muster von `lights.jdb`, Partikel über `"emitter"`-Knoten.
10. **Auslieferung:** eine mit `-c` gebaute Programmdatei je Spiel, signiert und verteilt nach dem Muster des Skills jdbrelease.

## Startprompt

Dieser Text beginnt die Claude-Code-Sitzung am Samstag im jdBasic-Repo auf dem Zweig `feat/endlos`. Vorher liegt der Plan als `jdb/endlos/PLAN.md`, und der jdBasic-MCP-Server ist verbunden.

```text
Wir bauen den Endlos-Kern in jdBasic. Lies zuerst PLAN.md vollständig
und danach den Skill jdbwrite. Er gilt für jede Zeile jdBasic.

Nachschlagen und Vorlagen:
- Befehle prüfst du mit dem MCP-Werkzeug jdb_doc unter vollem Namen
  und in doc/signatures.md. Was dort fehlt, gibt es nicht.
- Du probierst mit jdb_eval aus und lintest mit jdb_check.
- Einmal ganz liest du in doc/languages.md nur die langen Teile zu
  3D: "3D Scene Graph (SCENE.*)" bis zum Ende der Tabelle der Arten
  und die Absätze "Instances.", "Labels.", "Time.", "Physics.",
  "Zones.", "Figures.", "Playtests.", "Looking inside.", "Picking.".
- Lies die Seiten der Module TESTKIT, PLAYTEST und SCHEMA.
- Lies film.jdb, city.jdb und lights.jdb des Films Door 24. Das ist
  laufender Code desselben Autors: übernimm Stil, Typisierung und die
  Muster aus dem Abschnitt "Vorlagen aus dem Film Door 24", aber
  kopiere keine Inhalte des Films.

Regeln:
1. Arbeite die Phasen aus PLAN.md in Reihenfolge ab, beginnend mit
   Phase 0. Eine Phase ist fertig, wenn ihre Abnahme grün ist.
   Danach ein Commit mit der Phasennummer. Commits bleiben lokal,
   kein Push ohne Atomis Wort.
2. Führe die Phasen als Tickets nach dem Skill jdtrakr: die Tickets
   #1546 (Phase 0) bis #1559 (Phase 13) stehen unter Epic #1545 im
   Projekt jd3d, jedes blockiert
   vom vorigen. Fertige Phasen gehen mit einem Kommentar auf review.
   Fragen an Atomi werden eigene Tickets für ihn.
3. Erfinde keine Befehle der Sprache. Jeden Befehl, den du zum
   ersten Mal benutzt, prüfst du mit jdb_doc oder findest ihn in
   den Vorlagen, und probierst ihn mit jdb_eval aus.
4. Fehlt ein Befehl oder verhält sich einer anders als beschrieben,
   schreib es in OFFEN.md und nimm den Ausweichweg aus PLAN.md.
   Ändere nichts am Interpreter. Fehlt nur ein Build-Flag, baust
   du nach dem Skill jdbbuild.
5. Code ist englisch: Bezeichner, Kommentare, die Schlüssel der
   Datensätze und die Namen der Befehle. Deutsch sind nur Texte,
   die der Spieler liest.
6. Zustand und Regeln stehen nur in den sieben Zustandsmodulen. Sie
   rufen nichts aus SCENE, PHYSICS, TAPE, GFX oder GL auf, und kein
   Handle der Engine gelangt in sie hinein. Schreib jeden Code
   typisiert mit AS, so dass er auch unter -c bestünde.
7. Nur EKCMD ändert Spielzustand, nur EKINPUT liest Tasten und Maus.
   Jeder Spielerzustand hängt an einem Spielerindex, auch wenn es
   vorerst nur den Index 0 gibt. Koop selbst baust du nicht.
8. Bänder und Maschinen baut der Spieler frei auf dem Raster. Fest
   sind nur die Depots aus dem Datensatz.
9. EKVIEW rechnet erst reine Darstellungsdaten (Zahlen je Instanz,
   Ecken und Indizes) und reicht sie in einem zweiten Schritt an
   SCENE. Arbeiter, Werkzeuge und Maschinen modellierst du in Code.
   Eine Godot-Fassung baust du nicht.
10. Nach jeder Änderung läuft die Prüfschleife aus PLAN.md. Bilder
    siehst du dir nach dem Skill jdbeyes an. Maus und Tasten über
    das FFI nimmst du nur, wo TAPE nicht hinreicht, und sagst es
    vorher an.
11. Kein Wert einer Aufgabe steht im Code. Alles kommt aus tasks/.
12. Miss, bevor du optimierst. Budgets stehen im Abschnitt
    Prüfschleife.

Melde dich nach Phase 0 mit dem Inhalt von UMGEBUNG.md und danach
nach jeder Phase in drei Zeilen: was läuft, was offen ist, was als
Nächstes kommt.
```
