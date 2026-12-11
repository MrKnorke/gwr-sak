# GWR SAK

**Swiss Army Knife for Guild Wars** – eine moderne Sammlung von Werkzeugen für Guild Wars (Reforged), die sich bedient wie GWToolbox++, technisch aber neu aufgebaut ist: ein Launcher mit Kacheln, eine Symbolleiste im Spiel auf **Strg+F12** und eigene Plugins als DLLs. Das **Healpad** aus der GWR-Hub-App (dort „Healbot“) ist als Tool eingebaut.

## Bedienung

### Launcher (`GWR-SAK.exe`)

- Alle Module und Plugins erscheinen als **Kacheln**. Oben **suchst** du nach Name, Beschreibung, Tag oder Kategorie, die **Filter-Chips** (Alle, Aktiv, Widgets, Fenster, Tools, Plugins) zeigen die Anzahl.
- Der **Schalter** auf einer Kachel lädt das Modul ins Spiel oder entlädt es. Das **Leisten-Symbol** daneben legt fest, ob es in der Strg+F12-Leiste erscheint. Ein Klick auf die Kachel zeigt rechts die Details.
- **GW-Launcher-Plugins**: Der kleine Import-Button oben rechts öffnet das Plugin-Fenster. *Import from GW Launcher* übernimmt alles aus `Dokumente\GW Launcher\plugin` (Texturmods `.tpf`/`.zip`, `.dll`) samt `gMod.dll`, *Browse files...* einzelne Dateien. Die Kopien liegen in `game-plugins\` im Einstellungsordner. Jedes Plugin erscheint als Kachel unter **Plugins** und wird dort ein- und ausgeschaltet. Aktive Plugins lädt **Play** automatisch: Gw.exe startet angehalten, `gMod.dll` (mit `modlist.txt`) und DLL-Plugins werden geladen, dann läuft das Spiel weiter, wie bei GW Launcher.
- **Guild Wars**: Jeder laufende Client wird nach spätestens einer Sekunde angezeigt. **GWR SAK starten** lädt die Toolbox in diesen Client, **Unload** entfernt sie wieder sauber. Mit *Automatisch starten* passiert das bei jedem neuen Client von selbst, mit *Launcher nach Start schließen* verhält sich das Fenster wie der alte Toolbox-Launcher.
- **Strg+F12-Leiste**: Vorschau der Symbole in ihrer Reihenfolge. Per Drag & Drop umsortieren, per Klick festlegen, was beim Spielstart sichtbar ist.
- **Allgemein**: Hotkey der Leiste (Tastennamen wie im GWR Hub, z. B. `Strg+F12`, `alt+f11`), UI-Größe im Spiel, Namen unter den Symbolen.
- Alle Änderungen werden sofort gespeichert und von laufenden Clients **live übernommen**. Umgekehrt sieht der Launcher, was im Spiel geändert wurde.

Kommandozeile im Stil des alten Launchers:

```powershell
.\GWR-SAK.exe --inject            # in alle Clients laden, Fehler als Meldung
.\GWR-SAK.exe --inject --pid 1234 # nur in diesen Client
.\GWR-SAK.exe --quiet             # wie --inject, ohne Meldungsfenster
```

### Im Spiel

- **Strg+F12** blendet oben am Bildschirmrand die Leiste mit den Symbolen aller aktiven Module ein (**Esc** oder erneut Strg+F12 schließt sie).
  - **Klick** auf ein Symbol: Widget ein-/ausblenden bzw. Fenster öffnen/schließen. Hervorgehoben = sichtbar.
  - **Rechtsklick**: Einstellungen dieses Moduls.
  - **Zahnrad**: Einstellungsfenster mit denselben Kacheln wie im Launcher, plus den Einstellungen jedes Moduls.
- Solange die Leiste offen ist, lassen sich **Widgets verschieben** (Umrandung sichtbar). Ist sie zu, lassen Widgets jeden Klick zum Spiel durch.
- Bei ausgeblendeter Spiel-UI (Strg+Shift+H) und in Zwischensequenzen ist auch GWR SAK ausgeblendet.
- Module, die im Spiel handeln (Healpad), pausieren automatisch in **PvP**, auf Ladebildschirmen und in der Charakterauswahl.

### Sprache und Texturmods

- Die Oberfläche ist **Deutsch und Englisch**.
- Mitgeliefert (als dauerhafte Launcher-Plugins): vier Texturmods samt `gMod.dll`, darunter Minimalus UI v2.1 und die **GWR-Erweiterung** dazu (stellt Elemente um, die Minimalus unverändert lässt, z. B. den Waffensatz-Slot).

### Module

Nach Kategorien geordnet. „Art“ ist die Kachel-Kategorie im Launcher (Widget, Fenster, Tool).

#### Zeit und Läufe

| Modul | Art | Inhalt |
|---|---|---|
| **Clock** | Widget | Uhrzeit, 12/24 h, optional Sekunden |
| **Instance Timer** | Widget | Zeit seit Betreten der Karte (Run-Timer) |
| **Objective Timer** | Fenster | Zeiten je Missionsziel (Start/Ende/Dauer) für DoA, FoW, UW, Deep, Urgoz, Dungeons und ToPK, Verlauf früherer Runs (gespeichert unter `runs`), Klick sendet die Zeiten in den Gruppenchat, optional eigenes Fenster für den aktuellen Run und automatisches /age; kein LiveSplit |
| **Countdown & Stopwatch** | Fenster | Timer aus dem GWR Hub: Presets 30s–30m, ±-Schritte, Ton alle 30 s und bei 00:00 |
| **Vanquish** | Widget | Besiegte und verbleibende Gegner beim Vanquishen im Hard Mode |
| **History** | Fenster | Datierte Liste aller abgeschlossenen Missionen, Hard-Mode-Clears, Vanquishes, Dungeons und Quests, gespeichert in `Dokumente\Guild Wars` neben dem Templates-Ordner |

#### Kampf, Ziel und Skills

| Modul | Art | Inhalt |
|---|---|---|
| **Target** | Widget | HP des Ziels in %, absolut wenn bekannt, Balken; Gegenstände und Objekte mit Namen |
| **Distance** | Widget | Entfernung zum Ziel in % des Kompassradius und in Spieleinheiten, Farbe je Reichweite (angrenzend, nah, Bereich, Hörweite, Zauber, Geist) |
| **Target Info** | Fenster | Ziel im Guild Wars Wiki: Infobox, Skills mit Icons, Drops, Rüstung, Notizen |
| **Skillbar** | Widget | Recharge-Zeiten auf der Skillleiste, Färbung nach Restdauer des Effekts, optionaler Effekt-Monitor je Skill |
| **Effect Durations** | Widget | Restzeit auf den Effekt-Icons, Timer für eigene Geister (Bloodsong, Pain, Vampirism …), Vanquish-Zähler auf dem Hard-Mode-Icon, Korrektur der Aspekte (Urgoz/Deep) |
| **Skill Monitor** | Widget | Die letzten Skills jedes Gruppenmitglieds neben dem Gruppenfenster, Rahmen nach Ausgang (fertig, wirkt, abgebrochen, unterbrochen), Wirkbalken für lange Zauber |
| **Damage** | Widget | Schaden und Heilung je Gruppenmitglied als Balken am Gruppenfenster, DPS, `/dmg` Rangliste |
| **Party Statistics** | Fenster | Wie oft jedes Gruppenmitglied welchen Skill im Lauf benutzt hat (Anzahl und Prozent), Strg+Klick oder `/skillstats [reset \| <Mitglied> [<Skill>]]` postet es im Gruppenchat |
| **Alerting** | Tool | Bildschirm-Hinweise zum eigenen Charakter: roter Rand, wenn du Schaden bekommst; leicht rote Tönung unter 66 % Leben, dunkelrote unter 33 %; kurzes blaues Aufleuchten, wenn die Energie unter 50 % fällt. Farben (mit Deckkraft), Schwellen und Dauer einstellbar, Test-Knöpfe in den Einstellungen |
| **Alcohol** | Widget | Restzeit der aktuellen Alkoholstufe (Lunars und Salate werden herausgefiltert) |

#### Gruppe und Helden

| Modul | Art | Inhalt |
|---|---|---|
| **Healpad** | Tool | Raster aus dem GWR Hub, siehe unten |
| **Bonds** | Widget | Gehaltene Verzauberungen und Refrains je Gruppenmitglied neben dem Gruppenfenster; Klick wirkt, erneuter Klick entfernt |
| **HeroBoard** | Fenster | Alle Helden untereinander: Leben, Energie, Status und Skills, so viel das Fenster Platz hat (eine Zeile je Held, das Layout des Spiels mit Status an der Seite oder Status nach Zuständen/Hexen und Buffs sortiert). Verhalten aller Helden auf einmal setzen |
| **Hero Builds** | Fenster | Heldenteams: Helden hinzufügen, Templates laden, Verhalten setzen, Normal/Hard Mode |
| **Compact Party Window** | Tool | Spart Platz im Gruppenfenster: blendet Titel, Normal-/Hard-Mode-Knöpfe sowie Kick-, Verlassen-, Betreten- und Suchen-Knöpfe aus. Gedacht für die Minimalus-UI-GWR-Erweiterung |
| **SocialNetwork** | Fenster | Die Freundesliste wie ein Messenger: Online-Status, Charakter und Karte je Freund, Knöpfe für Flüstern, Gruppeneinladung und Entfernen. Freunde suchen und hinzufügen, Spieler ignorieren und die Ignorierliste verwalten, eigenen Status setzen, gängige Chatbefehle (/ff, /stuck, /age …) per Sprechblase. Enthält den **Dungeon Finder** (Kompass-Button in der Kopfzeile): Liste der Dungeons und der heutigen Zaishen Mission/Bounty/Vanquish; ein Klick reist in den Außenposten, in dem sich Gruppen dafür treffen, und postet dort auf Englisch im lokalen und im Bündnis-Chat, dass du eine Gruppe suchst (Text, Kanäle und Distrikt einstellbar, optional [HM]). Ebenso der **Handelschat** (Handels-Button daneben): Live-Handelschat aus Kamadan oder Ascalon von kamadan.gwtoolbox.com als Ansicht im selben Fenster, durchsuchbar (`/trade <Text>`), mit optionalen Warnungen für Stichwörter im Spielchat |

#### Builds und Charakter

| Modul | Art | Inhalt |
|---|---|---|
| **Builds** | Fenster | Team-Builds: in den Gruppenchat posten, laden, Pcons je Build, Import `[Name;Code]` aus der Zwischenablage |
| **Build Library** | Fenster | Durchsucht und verwaltet die Skill-Vorlagen im Templates-Ordner des Spiels: Ordner, Suche nach Name oder Skill, Filter nach Primär-/Sekundärprofession, PvE/PvP/Hero, Favorit/Meta/Testing (Zusatzdaten je Ordner in einer JSON). Mit Zufallsgenerator: würfelt einen Build für dich oder einen Helden aus deinen freigeschalteten Professionen und bekannten Skills (Max-Schaden-Waffe aus den Taschen, Attributsverteilung nach Wiki-Tabelle, Elite-Skill auf Platz 1), legt die Waffe an und lädt die Vorlage |
| **Hall of Monuments** | Fenster | Zeigt die Denkmal-Widmungen eines Charakters (Devotion, Valor, Resilience, Fellowship, Honor) mit den Punkten, die sie geben, von hom.guildwars2.com; Export als HoM-Code oder Link zum HoM-Rechner |
| **Notes** | Fenster | Eigene Notizen, automatisch gespeichert |

#### Karten und Navigation

| Modul | Art | Inhalt |
|---|---|---|
| **Minimap** | Widget | Ersetzt den Kompass des Spiels (der dabei ausgeblendet wird): begehbares Gebiet, Agenten nach Art, Reichweitenkreise, Pings und Zeichnungen der Gruppe (Klick pingt, Ziehen zeichnet, beides an die Gruppe), Quest-Markierung und Heldenflaggen, Kreise gegnerischer (optional eigener) Flächeneffekte, eigene Markierungen und Linien je Karte (Umschalt+Klick / Umschalt+Ziehen), Weg zur aktiven Quest-Markierung, Kameradrehung, Mausrad-Zoom, Klick zum Anvisieren |
| **Mission Map** | Widget | Missionskarte (U): Agenten, Kompassradius, Klick zum Anvisieren, begehbares Gelände (Rest abgedunkelt, Rand umrandet), eigene Routen je Karte per Rechtsklick, Linie zur aktiven Quest-Markierung entlang des kürzesten begehbaren Wegs (Wegfindung wie GWToolbox) |
| **World Map** | Widget | Weltkarte (M) mit GWToolbox' World Map und Cartographer vereint: alle Außenposten und Gebiete aufgedeckt; noch nicht erkundete Felder des Kontinents (plus nur per Tor-Glitch bzw. gar nicht erkundbare), Erkundung in % je Gebiet und Kontinent, auf der aktuellen Karte die lohnenden Standfelder mit Weg zum besten; begehbares Gelände aller Missionen (optional aller Gebiete) direkt aus `Gw.dat`; Elite-Skill-Bosse als Skill-Icons nach Profession/Kampagne mit allen erbeutbaren Skills und Drops (Wiki); grüne (einzigartige) Gegenstände je Gebiet und am Boss; Questgeber mit „!“ (pro Charakter gemerkt); alle Questziele des Logs (genau, zuletzt gesehen oder Zielgebiet) mit Weg zur aktiven Quest, Klick = aktive Quest; Reiseportale, Routen aus der Mission Map, Ortsnamen, gesperrte Gebiete, eigene Position, Strg+Klick reist; die monatlichen Nightfall-Schatztruhen (pro Charakter: zuletzt geöffnet im Tooltip); Panel auf der Karte mit Ebenen und Suche (Skill, Boss, Gegenstand, Gebiet); eigene Marker per Shift+Klick (auf einen Ort, ein Elite-Skill-Icon oder einen grünen Ring; Shift+Klick auf den Marker entfernt ihn; auch über Rechtsklick-Menü und Klick auf einen Suchtreffer), im Panel als Tabelle mit Gebiet, Elite-Skill und Gegenständen |
| **easyQuest** | Fenster | Alle Quests als eine Route wie ein Navi: beste Reihenfolge durch den nächsten Wegpunkt jeder Quest (laufen auf der Karte, zu Fuß über Grenzen oder Reisen zum Außenposten, Knopf „Travel“), neu geplant bei jedem Quest-Update und Kartenwechsel. Questgeber (NPCs mit „!“) werden eingeplant: in der Stadt alle zuerst, unterwegs die mit kleinem Umweg (einstellbar). Die nächste Station wird zur aktiven Quest (Weg auf Minimap/Mission Map), ein Widget zeigt Richtung, Restzeit und Gesamtzeit. In Missionen führt es von Ziel zu Ziel inklusive Bonus: Das Spiel kennt keine Positionen der Missionsziele, deshalb zeichnet easyQuest deinen Weg und die Orte der erledigten Ziele auf, behält je Mission den besten Lauf (mit Bonus vor ohne) und führt den nächsten Lauf daran entlang. Mit eigenen Markern auf der Weltkarte führt es stattdessen zu diesen, immer zuerst zum nächsten; eingeplant werden dann nur Ruf-Buffs (Sunspear-/Lightbringer-Kopfgelder, Kurzick-/Luxon-Segen, Eye-of-the-North-Segen), keine Quests oder Questgeber. Ein Marker gilt als erreicht, sobald du in seiner Nähe bist (ein Elite-Marker auch, wenn der Skill gelernt ist) |
| **Travel** | Fenster | Außenposten suchen, Distrikt, Favoriten, Neuversuch bei vollem Distrikt, Zaishen-Knöpfe, Urgoz/Deep per Passierschein, nächster Außenposten, `/tp <Name oder Alias> [ae/ee/de/…]`, `/tp outpost\|zm\|zb\|zv\|zc\|urgoz\|deep\|stop`, `/zm travel` |
| **Daily Quests** | Fenster | Zaishen Mission/Bounty/Combat/Vanquish, Wanted, Vanguard, Nicholas, Wochenboni für die nächsten Tage; `/zm /zb /zc /zv /nicholas /weekly [tomorrow]` |

#### Inventar und Handel

| Modul | Art | Inhalt |
|---|---|---|
| **Inventory Manager** | Fenster | Inventarübersicht (`/inventory`): alle Taschen, alle Truhenfächer, das Materiallager oder alles zusammen in einem großen Raster mit Item-Icons aus `Gw.dat`, Suche und Gesamtwert. Je Item: Händlerwert, Kamadan-Händlerpreis (Materialien, Runen, Insignien), Wiederverwertungs-Materialien, Nicholas the Traveler und die Sammler aus dem Wiki (Ort, was sie nehmen und geben) als Links. Strg+Klick verschiebt zwischen Taschen und Truhe (Strg+Umschalt+Klick: Anzahl wählen), „Kit in der Hand behalten“: einmal mit dem Kit wiederverwerten, danach jedes angeklickte Item, Rechtsklick oder Esc beendet; Strg+Klick auf ein Wiederverwertungskit verwertet alles Angehakte, `/sort [storage]` sortiert |
| **Account Inventory** | Fenster | Merkt sich die Items aller Charaktere und der Truhe; alles auf einmal durchsuchen |
| **Market** | Fenster | Artikel und Kauf-/Verkaufsangebote von gwmarket.net, live, mit Favoriten |
| **Pcons** | Fenster | Hält gewählte Verbrauchsgüter aktiv (Cons, Süßigkeiten, Alkohol, Lunars, Stadt-Speedboost, XP-Rollen), füllt im Außenposten aus der Truhe nach, Auswahl pro Charakter |

#### Welt-Overlays

| Modul | Art | Inhalt |
|---|---|---|
| **Danger Rings** | Widget | Gegnerische Flächeneffekte (Meteorschauer, Feuersturm, Mahlstrom, Chaossturm, Lavafontäne, Fallen …) als pulsierende Warnkreise auf dem Boden der Spielwelt; eigene AoE optional in Grün |
| **Skill Range Rings** | Widget | Beim Überfahren eines Skills dessen Reichweite als Ring auf dem Boden: AoE-Radius (bei gezielten Zaubern am Ziel), Hörweite für Rufe, Geisterreichweite für Rituale |
| **Loot Beacons** | Widget | Lichtsäule mit pulsierenden Ringen auf Drops, ausgewählt nach Seltenheit, Kamadan-Händlerpreis (zwei Schwellen) oder eigenen Namensregeln (Text oder `/Regex/`) |

#### Komfort und Steuerung

| Modul | Art | Inhalt |
|---|---|---|
| **Hotkeys** | Fenster | Eigene Tasten/Maustasten: Chat, Item, Buff ab/an, NPC anvisieren, Laufen, Dialog, Modul zeigen, Pcons, Build, Helden flaggen, Ausrüstung anlegen, Spieltasten senden, Tier-Befehle, Gruppen an/aus; Bedingung „in Reichweite eines NPCs“; Hotkeys lassen sich in Gruppen ordnen |
| **Chat Commands** | Tool | `/chest /deposit /withdraw /dialog /target /dropbuff /hm /nm /tick /enter /leave /load /scwiki /resize /fps /show /hide /gwr`, `/gwrhelp` |
| **cutSkip** | Tool | Überspringt Zwischensequenzen automatisch (`GetIsInCinematic` → `SkipCinematic`), einmal pro Sequenz, optional nach einstellbarer Verzögerung und mit Hinweis. In einer Gruppe ist das deine Stimme zum Überspringen. Knopf „Jetzt überspringen“ in den Einstellungen |
| **UI Storage** | Fenster | Speichert Position und Größe der Spielfenster (die Fenster-Einträge der Interface-Einstellungen, `GetWindowPosition`/`SetWindowPosition`, wie GWToolbox) und der GWR-Fenster und -Widgets als benannte Layouts und lädt sie wieder: per Klick, Doppelklick oder `/uistorage <Name>`; `/uistorage save <Name>` speichert. Je Layout wählbar, welche Fenster es wiederherstellt; optional auch, welche Spielfenster offen sind |

#### Info und Diagnose

| Modul | Art | Inhalt |
|---|---|---|
| **Info** | Tool | Karte, Distrikt, Positionen, IDs (Klick kopiert) |
| **Latency** | Widget | Aktueller und durchschnittlicher Ping, `/ping` postet ihn im Gruppenchat |
| **Server Info** | Widget | IP-Adresse des Spielservers und sein Standort (ipapi.co, Ersatz ipwho.is; je Server gemerkt) |
| **Texture Recorder** | Tool | Findet den Texmod-Hash (`GW.EXE_0x….dds`) von allem auf dem Bildschirm, auch in der Charakterauswahl, und speichert die Textur als `.dds` – zum Bauen eigener Texturmods |

Eigene Module von GWR SAK sind Healpad, HeroBoard, Build Library, SocialNetwork (mit Dungeon Finder), History, Hall of Monuments, easyQuest, Account Inventory, Alerting, cutSkip, Compact Party Window und Texture Recorder; die übrigen sind Portierungen der gleichnamigen GWToolbox++-Features. Gegenüber dem Original fehlt noch:

- **Skill-Icons**: werden wie bei GWToolbox aus `Gw.dat` gelesen (Bonds, Target Info, Party Statistics, World Map). Solange ein Icon lädt oder nicht gelesen werden kann, steht dort eine Kachel mit Kürzel (z. B. „PB“) in Professionsfarbe.
- **Effect Durations**: Geister-Timer erscheinen als eigene Icon-Reihe unter den Effekten statt als Effekt-Icons im Spiel (dafür fehlt `AddCustomEffect` in dieser GWCA-Version).
- **Builds**: kein Reroll auf einen anderen Charakter, keine Skill-Sperren für Helden, kein Import der GWToolbox-Builddateien.
- **Damage**: keine Aufschlüsselung des Zustandsschadens.
- **Party Statistics**: gezählt wird jede Aktivierung, wie bei GWToolbox auch unterbrochene.
- **Minimap**: eigene ImGui-Darstellung statt GWToolbox' Direct3D-Renderer; eigene Markierungen sind Kreise und Linien (keine Polygone, nicht auf dem Gelände der Spielwelt); keine Schattenschritt-/Recall-Linie, kein Flaggen per Minimap.
- **Danger Rings, Skill Range Rings, Loot Beacons**: feste D3D9-Pipeline statt GWToolbox' Shadern (Ausblenden mit der Entfernung auf der CPU); Gelände-Anpassung nur über Heightfield und begehbare Ebenen, ohne GWToolbox' Index der Objekt-Oberflächen (Geländer, Kisten); Loot-Ringe als Geometrie statt Textur aus `Gw.dat`; keine Preise aus der Pre-Searing-Tabelle.
- **Mission Map**: Gelände und Routen per ImGui statt Direct3D; keine Minimap-Ebenen (Pings, Effekte), keine eigenen Quest-Markierungen. Die Wegfindung zur Quest-Markierung kennt keine Teleporter und Reiseportale innerhalb eines Gebiets und keine Wege in andere Gebiete; geschlossene Tore umgeht sie.
- **World Map**: „bereits erbeutet“ wird nur für die eigenen Professionen erkannt; Portale eines Gebiets erscheinen erst, nachdem du es einmal mit GWR SAK betreten hast; keine gebietsübergreifende Wegfindung. Erkundete Felder kennt das Spiel nur für den Kontinent, auf dem du gerade bist; welche Felder überhaupt erkundbar sind, stammt aus den mit GWToolbox' Cartographer gebackenen Daten (`CartographyData.h`). Questgeber meldet das Spiel nur für NPCs in deiner Nähe: ein Questgeber erscheint, sobald der Charakter einmal im Gebiet war, und verschwindet, wenn er ihn ohne „!“ sieht – eine Liste aller Quests mit Voraussetzungen gibt es nicht. Questziele in anderen Gebieten sind genau, wenn du mit der Quest schon dort warst, sonst steht der Stern am Zielgebiet. Die Grünen stammen aus den Wiki-Listen „unique items by drop location“ (`scripts/make-green-items.py`); jeder Boss, der eins droppt, bekommt einen grünen Ring an seinem Platz: genau, wenn er in der Elite-Boss-Liste steht oder einmal mit GWR SAK gesehen wurde, sonst ungefähr nach der Gebietskarte im Wiki (`<Gebiet>/Map`, `scripts/data/green-items/boss_spots.tsv`), die an Elite-Bossen und Außenposten ausgerichtet wird. Truhen und normale Gegner bleiben ein Zähler am Gebiet. Die Wege der Missionen sind das begehbare Gelände der Karte, keine geplante Route.
- **Market**: nur Stöbern, kein eigener Shop.
- **Inventory Manager**: kein Verkaufen/Identifizieren in Massen, keine Kontextmenüs im Inventar des Spiels; Item-Icons, die nicht als ATEX-Bild in `Gw.dat` liegen, erscheinen als Kürzel; Truhenfächer aus einem früheren Außenpostenbesuch werden nur bis zum Neuladen gemerkt.
- **Chat Commands**: von den rund 50 GWToolbox-Befehlen sind die gängigsten übernommen (Liste mit `/gwrhelp`).

### Healpad

Ein Raster, das automatisch auf den HP-Balken des Gruppenfensters liegt (dieselben Balken, an denen sich das Damage Meter ausrichtet): **eine Reihe je Balken**, also Spieler, Helden, Gefolgsleute sowie Verbündete, Tiergefährten und Beschwörungen. Die Reihen folgen der Gruppe von selbst, Anzahl und Position musst du nicht einstellen. **Spalten = Fertigkeiten** (1–8, Standard 4). Ein **Mausklick auf Zelle (Balken, Spalte)** wählt das Gruppenmitglied aus und setzt nach *Delay select → skill* (20–300 ms, Standard 100 ms) die Fertigkeit ein. Während eine Folge läuft, werden weitere Klicks ignoriert (Watchdog nach 1,5 s). Ist das Gruppenfenster ausgeblendet, gibt es kein Raster.

- **Auge** über dem Raster: Raster ein-/ausblenden (oder über die Strg+F12-Leiste).
- **Spaltenfarben** (Rot, Gelb, Blau, Grün, Weiß), sehr transparent, damit die HP-Balken sichtbar bleiben.
- **Gespeicherte Konfigurationen**: Name + *Save*, gleicher Name (Groß-/Kleinschreibung egal) überschreibt, *Load* stellt wieder her, zweimal *X* löscht. Bis zu 30, Namen bis 32 Zeichen.

Zwei Arten, einen Klick auszuführen:

1. **Direkt (empfohlen)**: Ziel wechseln und Fertigkeits-Slot über die Spiel-API einsetzen (wie GWToolbox' Bonds-Widget). Keine Tastenbelegung nötig, die Spalte bestimmt den Slot 1–8.
2. **Tasten (wie die App)**: erst die **Auswahltaste** des Gruppenmitglieds (deine Taste für „Gruppenmitglied N auswählen“, z. B. `F1`), dann die **Skill-Taste** der Spalte (Standard `1`, `2`, `3`, `4`). Tastennamen wie im GWR Hub (`strg+3`, `einfg`, `1 (ZB)` …), gesendet als Scancodes einer deutschen Tastatur. Schlägt die Auswahltaste fehl, wird keine Skill-Taste gesendet. Verbündete, Tiergefährten und Beschwörungen haben keine Auswahltaste; für sie gilt nur der direkte Modus.

## Technik

| | GWToolbox++ | GWR SAK |
|---|---|---|
| Sprache / Build | C++, vcpkg, viele Abhängigkeiten | C++23, CMake-Presets, FetchContent, 3 Bibliotheken |
| UI | Dear ImGui (älter) | Dear ImGui 1.93.1, eigenes Theme, Vektor-Icons, DPI-fähig |
| Einstellungen | INI | JSON mit compile-time Reflection (glaze 9.1) |
| Launcher | Prozessauswahl | Kachel-Konfiguration, gleiche UI-Bibliothek wie im Spiel |
| Plugins | C++-Klassen über DLL-Grenzen | versionierte ABI (`kAbiVersion`), nur C-Typen über die Grenze |
| Tests | – | Catch2 3.16, 143 Testfälle (inkl. Wiki-Parser, Daily-Rotation, Gelände-Raster, Wegfindung, Party Statistics, Welt-Overlays) plus 3 Live-Netzwerktests |
| Spiel-API | GWCA | GWCA 4.8.10 (vorkompiliert aus GWToolbox++, Quelltext nicht öffentlich) |

Alles ist 32-Bit (x86), weil `Gw.exe` ein 32-Bit-Prozess ist. Exe und DLLs sind statisch gegen die C++-Laufzeit gelinkt, es ist also keine VC++-Redistributable nötig.

### Aufbau

```
CMakeLists.txt, CMakePresets.json   Build (Presets vs2026, vs2022, ninja-x86)
cmake/                              Compiler-Optionen, Abhängigkeiten (FetchContent)
third_party/gwca/                   GWCA: Header, gwca.lib, gwca.dll (MIT)
src/common/                         Katalog, Profil (JSON), Pfade, Tastennamen, Log
src/ui/                             Theme, Icons, Widgets, Kachelansicht (Launcher + Spiel)
src/sdk/                            Plugin-Schnittstelle (IModule, HostApi, ModuleBase, Widget-Helfer)
src/launcher/                       GWR-SAK.exe: D3D11-Fenster, Prozesse, Injektion
src/core/                           gwr_core.dll: GWCA, DX9-Overlay, Strg+F12-Leiste, Module
src/core/src/modules/               eingebaute Module (inkl. Stufe-1-Portierungen aus GWToolbox)
src/core/src/game/                  Spiel-Helfer: Textdekodierung, Gruppenfenster, Karten-Geometrie, Chat-Warteschlange, Build-Lader, HTTP, WebSocket, Wiki-Parser, Handelsprotokolle, Welt-Renderer (zeichnet zwischen Welt und HUD), Geländehöhe, AoE-Erkennung
src/core/src/modules/healpad/       Healpad (Tool)
src/core/src/modules/dungeonfinder/ Dungeon Finder (Ansicht im SocialNetwork-Fenster)
tests/                              Unit-Tests
scripts/build.ps1                   bauen, testen, dist\GWR-SAK.zip erstellen
scripts/update-gwca.ps1             GWCA aus GWToolbox++ aktualisieren
```

Ablauf im Spiel: Der Launcher lädt `gwr_core.dll` per `CreateRemoteThread(LoadLibraryW)`. Die DLL lädt `gwca.dll` aus ihrem eigenen Ordner (verzögertes Laden), initialisiert GWCA und hängt sich in Render-Callback, Game-Thread und Fensterprozedur. Beim ersten Frame startet sie ImGui auf dem D3D9-Gerät, liest `profile.json` und lädt die aktivierten Module bzw. Plugin-DLLs.

### Dateien

- `%LOCALAPPDATA%\GWR-SAK\profile.json`: aktive Module, Sichtbarkeit, Leiste, Hotkey (Launcher und Spiel teilen sie)
- `%LOCALAPPDATA%\GWR-SAK\modules\<id>.json`: Einstellungen je Modul (z. B. Healpad-Raster und Konfigurationen)
- `%LOCALAPPDATA%\GWR-SAK\imgui.ini`: Fensterpositionen im Spiel
- `%LOCALAPPDATA%\GWR-SAK\logs\`: `launcher.log`, `core-<pid>.log`
- **Portabel**: Eine leere Datei `portable` neben `GWR-SAK.exe` legt alles in `settings\` neben die Exe.

## Bauen

Voraussetzung: Visual Studio 2026 oder 2022 (bzw. Build Tools) mit „Desktopentwicklung mit C++“. CMake ist dort enthalten. Abhängigkeiten lädt CMake beim ersten Konfigurieren selbst.

Am einfachsten: `Build.bat` im Projektordner doppelklicken. Oder in PowerShell:

```powershell
.\scripts\build.ps1
```

Das konfiguriert, baut (Release), führt die Tests aus und legt `dist\GWR-SAK\` sowie `dist\GWR-SAK.zip` an. Von Hand:

```powershell
cmake --preset vs2026
```

```powershell
cmake --build build/vs2026 --config Release
```

```powershell
.\build\vs2026\tests\gwr_tests.exe
```

Ausgabe in `build\vs2026\bin\`: `GWR-SAK.exe`, `gwr_core.dll`, `gwca.dll`.

## Eigenes Plugin

Ein Plugin ist ein Ordner unter `plugins\` mit einer `plugin.json` und einer 32-Bit-DLL:

```json
{ "id": "my_plugin", "name": "My Plugin", "description": "…", "icon": "star",
  "category": "widget", "tags": ["demo"], "dll": "my_plugin.dll", "gameplay": false }
```

```cpp
#include <gwr/sdk/Widget.h>

struct MySettings { int counter = 0; };

class MyPlugin final : public gwr::sdk::ModuleBase<MySettings> {
public:
    MyPlugin() : ModuleBase("my_plugin") {}
    void __cdecl Draw(bool* visible) override {
        if (!*visible) return;
        if (gwr::sdk::BeginWidget("My Plugin", ImVec2(200, 200))) ImGui::Text("%d", settings_.counter);
        gwr::sdk::EndWidget();
    }
    void __cdecl DrawSettings() override {
        if (ImGui::Button("+1")) { ++settings_.counter; RequestSave(); }
    }
};

GWR_EXPORT_PLUGIN(MyPlugin)
```

Einstellungen werden automatisch als JSON gespeichert (Reflection über glaze, die Struktur darf nicht in einem anonymen Namespace stehen). Ein Plugin linkt `gwr_sdk` und `gwr_ui` (plus `gwca`, wenn es die Spiel-API nutzt) und legt DLL und `plugin.json` in `bin\plugins\<id>\` ab. Plugins müssen mit derselben Dear-ImGui-Version gebaut sein wie der Kern; sonst lehnt der Kern sie mit einer Meldung auf der Kachel ab.

Verfügbare Icon-Namen: `clock timer heart ruler stopwatch notes info puzzle heal gear search close pin power eye eye-off lock unlock grid play pause stop plus minus inject folder refresh check star bar alert user save trash`.

## Hinweise

- **Nicht zusammen mit GWToolbox++** im selben Client verwenden: beide hängen sich in dieselben Spielfunktionen. GWR SAK erkennt das und startet dann nicht.
- Unterstützt wird der **DirectX-9-Renderer** von Guild Wars. Läuft der Client mit OpenGL ES, meldet GWR SAK das und beendet sich.
- Läuft Guild Wars als Administrator, muss auch `GWR-SAK.exe` als Administrator laufen.
- Eine Spiel-Aktualisierung kann ein neues `gwca.dll` erfordern: `.\scripts\update-gwca.ps1`, danach neu bauen.
- Automatisierung ist laut ArenaNet-Regeln nicht erlaubt. Healpad und Bonds führen pro Klick genau eine Aktion aus. Pcons benutzt Verbrauchsgüter selbstständig, genau wie in GWToolbox; ob du das nutzt, entscheidest du. Healpad, Bonds, Pcons und Hotkeys pausieren in PvP, auf Ladebildschirmen und in der Charakterauswahl.
- **Online-Dienste**: Target Info ruft `wiki.guildwars.com` ab (nur der englische Name des Ziels), die World Map ebenso beim Überfahren eines Elite-Bosses (nur dessen Name; abschaltbar), Trade verbindet sich mit `kamadan.gwtoolbox.com` und Market mit `gwmarket.net`. Es werden keine Charakter- oder Kontodaten gesendet. Die Protokolle sind mit `gwr_tests.exe "[.network]"` gegen die Live-Server prüfbar.
- **World Map – Aufdecken** ändert wie GWToolbox zwei Stellen im Spielcode (ein Sprung, eine Umleitung). Wird die Option oder das Modul abgeschaltet, stellt GWR SAK den Originalcode wieder her. Findet es die Stellen in einer neuen Spielversion nicht, bleibt die Option einfach wirkungslos.

## Lizenz und Dank

GWCA und die Grundideen stammen von [GWToolbox++](https://github.com/gwdevhub/GWToolboxpp) (MIT, © Guild Wars Dev Hub). Dear ImGui (MIT), glaze (MIT), Catch2 (BSL-1.0). Der `Gw.dat`-Entpacker und ATEX-Decoder (`src/core/src/game/gwdat`) stammen aus [GuildWarsMapBrowser](https://github.com/Jonathan-Greve/GuildWarsMapBrowser) von Jonathan Bjørn Greve, über GWToolbox++.
