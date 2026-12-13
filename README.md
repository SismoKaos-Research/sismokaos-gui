# sismokaos-gui

A desktop application for the SismoKaos workflow. Its centre is the
**study**: the same analyses run on several earthquakes, from the stations
around each one, with the results side by side. Around that it downloads
continuous seismic data from AFAD/TDVMS and FDSN services, reads the
waveforms you already have, extracts statistical and chaotic features,
computes catalog-based seismicity indicators, classifies time windows by
their time to an earthquake, splits a catalog into seismic regions, and runs
the ayzek early-warning pipeline. Everything runs inside the application; no
Python, Qt or other installation is needed. Turkish and English, switchable
while running. Linux, Windows and macOS.

For building from source, the code layout and how to add a page, see
[DEVELOPING.md](DEVELOPING.md).

## Contents

1. [Install and update](#install-and-update)
2. [The window](#the-window)
3. [First study in ten minutes](#first-study-in-ten-minutes)
4. [Studies: the same analysis on several earthquakes](#studies-the-same-analysis-on-several-earthquakes)
5. [What the numbers mean and what changed](#what-the-numbers-mean-and-what-changed)
6. [The map](#the-map)
7. [Data: TDVMS campaigns and FDSN pulls](#data-tdvms-campaigns-and-fdsn-pulls)
8. [Filter and window, Chaos features: feature extraction](#filter-and-window-chaos-features-feature-extraction)
9. [Machine learning: models and experiments](#machine-learning-models-and-experiments)
10. [Catalog, Sub-regions and Figures: earthquakes, faults, labels, figures and regions](#catalog-sub-regions-and-figures-earthquakes-faults-labels-figures-and-regions)
11. [Indicators: catalog-based seismicity indicators](#indicators-catalog-based-seismicity-indicators)
12. [Density maps: where the earthquakes cluster, window by window](#density-maps-where-the-earthquakes-cluster-window-by-window)
13. [Early warning page: ayzek](#early-warning-page-ayzek)
14. [Settings page](#settings-page)
15. [Where files live](#where-files-live)
16. [Known limits](#known-limits)
17. [Troubleshooting](#troubleshooting)
18. [Licence](#licence)

## Install and update

One command installs the latest release for the current user. The same
command, run again later, updates it.

```sh
# Linux (x86_64) and macOS
curl -fsSL https://raw.githubusercontent.com/SismoKaos-Research/sismokaos-gui/main/install.sh | sh
```

```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/SismoKaos-Research/sismokaos-gui/main/install.ps1 | iex
```

The script downloads the bundle for your platform from the latest GitHub
release, checks it against the release's `SHA256SUMS`, and installs it:

| | installed to | start it from |
|---|---|---|
| Linux | `~/.local/opt/sismokaos-gui/sismokaos-gui.AppImage` | the applications menu (*sismokaos-gui*), or `sismokaos-gui` in a terminal if `~/.local/bin` is on your PATH |
| macOS | `~/Applications/sismokaos-gui.app` | Launchpad or Finder |
| Windows | `%LOCALAPPDATA%\Programs\sismokaos-gui\` | the Start Menu entry *sismokaos-gui* |

Your settings, campaigns and results are stored elsewhere (see [Where files
live](#where-files-live)); installing, updating and uninstalling never touch
them.

**Updating.** The application looks for a newer release when it starts and
offers *Update now*, which closes it, replaces the installation and starts
the new version. *Help → Check for updates…* does the same on demand, and
*Help → Check for updates at start* turns the automatic check off. You can
also run the install command above again, or the copy the installer left
beside the application (`update` on Linux and macOS, `update.ps1` on Windows).

An update never replaces an application that is still running. With jobs
running, *Update now* says how many and asks; if the application does not
close, nothing is started. The updater itself waits for the application to
end and gives up, changing nothing, if it has not; it installs the new
version beside the old one and swaps the two, and puts the old one back if
the swap fails.

**A specific version.** `install.sh --version 0.2.0`, or on Windows
`$env:SISMOKAOS_VERSION = "0.2.0"` before the one-liner.

**A beta version.** Betas are published as pre-releases and are never
installed or offered by default. Ask for one by its version:

```sh
curl -fsSL https://raw.githubusercontent.com/SismoKaos-Research/sismokaos-gui/main/install.sh | sh -s -- --version 0.4.0-beta.1
```

```powershell
$env:SISMOKAOS_VERSION = "0.4.0-beta.1"; irm https://raw.githubusercontent.com/SismoKaos-Research/sismokaos-gui/main/install.ps1 | iex
```

A beta replaces the installed version and keeps your data. Its update check
offers a later beta of the same version or the final release, never an older
stable one; `install.sh --version 0.3.0` goes back. What a beta changes and
what is asked of its testers is in `docs/RELEASE-NOTES-<version>.md`.

**Uninstalling.** `install.sh --uninstall` or `.\install.ps1 -Uninstall`
removes the application, the launcher and the shortcut, and keeps your data.

**macOS note.** The bundle is not notarised. The installer removes the
quarantine flag so it opens normally. If you download the zip by hand
instead, run `xattr -dr com.apple.quarantine sismokaos-gui.app` once.

**Without the script.** Every release on the
[releases page](https://github.com/SismoKaos-Research/sismokaos-gui/releases)
has the AppImage, the Windows zip (unpack anywhere, run
`sismokaos-gui.exe`) and the macOS zip.

## The window

The **sidebar** on the left holds the **study card** (the open study's name;
a click opens the study menu: new, open, recent, close) and the pages:

| page | what it holds |
|---|---|
| **Home** | *Overview*: the next step, the study at a glance, a card per module with its steps and their state; *Runs*: which recipe has been run on which case ([Runs](#runs)) |
| **Map** | the earthquakes and the stations together; pick earthquakes or draw an area, follow them in time ([The map](#the-map)) |
| **1. Catalog** | 1 Catalog and area · 2 Sub-regions (SOM) · 3 Indicators · 4 Density maps |
| **2. Waveforms** | 1 Cases · 2 Data · 3 Filter and window · 4 Chaos features · 5 Figures · 6 Comparison |
| **3. Machine learning** | 1 Dataset and classes · 2 Models · 3 Tuning · 4 Results and comparison |
| **Early warning** | the ayzek pipeline |
| **Settings** | language, look, tools, notifications |

Each of the three module pages is a row of numbered **steps**, done from
left to right; rest the pointer on a step's tab to read what it is for. The
header above the page gives its name, the same as in the sidebar (rest the
pointer on it for a line on what the page is for), and a green
**Next: … →** button that goes to the next step (on the last step, to the
next module). A step that has a way on of its own, such as *Next: get
waveforms →* on Cases or *Split into sub-regions* on Catalog and area, shows
that one instead: there is one way on at a time. Alt+1 … Alt+7 jump to a page, and so do Ctrl+1 … from the
*View* menu. The window's title names the open study.

**The context bar and the active case.** Over the steps of the three module
pages is a bar with the study's **active case** (a choice), its time and
span, its **station** (a choice; hidden on steps that work on the whole
case) and a **status** that the step fills in: how many events the catalog
keeps, how many of the case's stations have waveforms, whether this case's
run of the step's recipe is done, stale, failed or waiting. The active case
is one for the whole application: choosing a case or a station in any bar
(or on the Cases step) chooses it on every page.

**Each step's strip.** Under the bar, a strip one line high names the step,
says what to do there and holds the step's buttons; a step that edits a
recipe names it, with its revision, in a small line over that. The
buttons: *Run for this case*, *Run for every case* or
*Run missing and stale (n)* hand the recipe to the Runs tab, which queues
what is missing, stale or failed, **and leave you on the step**: the strip
at the bottom of the window shows the runs. A *Next: … →* button there
leads on within the module.

**With or without a study.** The steps of a tool (Catalog and area,
Sub-regions, Indicators, Filter and window, Chaos features, Figures, the
machine-learning steps) also work with no study: their fields are then their
own. With a study open, the tick *Use the inputs of the study* at the top of
such a step takes the catalog, the case, the station and its waveforms from
the study; untick it to work on files of your own ([Tool steps and the open
study](#tool-steps-and-the-open-study)).

While no study is open, the steps of the study workflow show a bar with
*New study…* and *Open study…*, and Home shows, until you press *Got it*, a
card *First time here?* with the three first steps and a link to this
manual.

**Menus.**

| menu | entries |
|---|---|
| *File* | *New study…* (Ctrl+N), *Open study…* (Ctrl+O), *Open recent*, *Study inputs…*, *Open the study folder* (Ctrl+Shift+O), *Reload the study from disk*, *Close study* (Ctrl+W), *Quit* |
| *View* | the pages, *Jobs* (Ctrl+J), *Language*, *Theme* |
| *Help* | *Open the manual* (F1), *Report a problem…*, *Copy diagnostics*, *About*, *Check for updates…*, *Check for updates at start* |

A study folder, or its `study.toml`, dropped on the window opens that study.

**One study, one window.** A study is open in one window at a time: a second
copy of the application that opens the same folder is told who holds it. A
lock left by a crash on the same computer is taken over; one from another
computer can be opened after a question (*Open anyway*), at your own risk. If
`study.toml` was changed by something else while the study is open (edited by
hand, say), the next change is not saved over it: a banner says so and offers
*Reload*.

On every page the one filled button is the page's main action (*Run*,
*Fetch*, *Add from catalog…*). An empty table or log says what to do to fill
it.

**Hover help.** Every option explains itself: rest the pointer on a field,
its label or a button and a box says what it does, its unit and, where there
is one, the default.

**Jobs.** The strip at the bottom says what is running and how far it is.
Click *Jobs* on its right (or *View → Jobs*, Ctrl+J) to open the jobs panel,
which lists everything the application runs (it starts closed each time the
application is opened, to leave the page its room): a download campaign, a scan of
your waveform folders, a recipe on a case. Each job shows its state,
progress, elapsed time and, when selected, its live log. *Cancel* stops a job
cooperatively. *Copy log* puts the log on the clipboard for a bug report,
and *Clear finished* takes the ended jobs off the list. The strip counts
what runs and what is queued behind it. When a job fails, the strip says so
and becomes a link (*show what went wrong*) that opens the panel on that
job.

**When long work ends.** With *Tell me when jobs end* on the Settings page,
the application shows a desktop notification, and makes its taskbar or dock
entry ask for attention, when work that took at least a minute ends or fails
while its window is not in front. A job that fails while others go on is
announced at once; runs still waiting in the queue count as work, so the end
is announced once. *Keep the computer awake while jobs run* (off by default)
stops the computer from going to sleep by itself during a job: on Windows
through the system, on macOS through `caffeinate`, on Linux through
`systemd-inhibit`, and where that command is missing the box is disabled and
says so. The screen may still switch off, and closing a laptop's lid still
suspends it.

**Numbers** are written with a decimal point everywhere, in both languages,
in fields, tables and files alike. A comma typed into a number field is
taken as the decimal point.

**Language.** The *EN / TR* switch in the header (or *View → Language*)
changes the language immediately; the choice is remembered.

**Theme.** *View → Theme* or the Settings page chooses a light or a dark
look, or follows the system. Figures written to files stay on a white
background in both.

**Maps.** Every map in the application is the same widget: drag to pan, turn
the wheel to zoom, double-click to fit everything, rest the pointer on a
marker to read what it is, click a marker to select it. See
[Maps and fault lines](#maps-and-fault-lines).

Closing the window while jobs run asks first, naming each job and how long
it has run, and how many more are queued and will not run: *Stop them and
quit* or *Keep running*. What a run has not finished is lost and starts
again next time; finished runs are kept.

## First study in ten minutes

This is the shortest path from nothing to a comparison. Each step is
described in full in the next section.

1. **New study.** *File → New study…* (or *New study…* on Home, or the
   study card in the sidebar). Choose an empty folder and give the study
   a name. All results of the study are written under this folder.
2. **Set up the study.** The dialog that follows has two parts, and both can
   be left for later (*Not now*):
   - *Earthquake catalog*: *Start with the built-in list* (large earthquakes
     around Türkiye, enough to pick the earthquakes of the study) or *Use my
     own file* (an AFAD export, needed later for the Indicators and for the
     Features calibration).
   - *Waveform folders*: *Add folders…* and pick the folder or folders that
     hold the miniSEED you already have. A folder of station folders, such
     as `stations/ELZG/…`, is added once, as `stations`. Skip this if you
     will download the data with the Data step.

   *Done* lands on **2. Waveforms → 1 · Cases**. Folders you added are
   scanned in the
   background: a quick pass first, which tells the page which stations they
   hold, then an exact one.
3. **Add the cases.** On the **Map**, click the earthquakes you want (or
   draw an area and tick them in the list) and press *Add as cases →*; or,
   on the Cases step, *Add from catalog…* lists the earthquakes, largest
   first, with a map beside them. Pick one earthquake, or several with Ctrl
   or Shift, and each becomes a case with the stations nearest to it that
   have data. Or start from your data: *Stations I have data for* limits the
   list to earthquakes close to the stations found in your folders, and
   *only where my waveforms cover the span* to those you can study with what
   you have. Set the **span** (the days before the earthquake that are
   studied) and *Add case*. *Add reference date…* adds a date with no
   earthquake for comparison.
4. **Waveforms.** The cases table says for each case how many of its ticked
   stations have data in the span, and the station table of the selected
   case says how many days. If some are missing, either add the folder that
   holds them (*Waveforms…*) or press *Next: get waveforms →*: it opens
   the **Data** step on a panel that lists the case's stations, what the study
   has and what is missing. *Download the missing data* asks for all of it
   and files it in the study. Stations of AFAD's portal are requested there,
   which needs a mailbox set up once (the panel explains it and offers
   *Set up the mailbox…*); the others come from an FDSN service and need
   nothing.
5. **Runs.** On **Home → Runs**, *New recipe* saves one tool's settings
   under a name: Indicators, Features or Classification (or press *Save as
   study recipe…* on the Indicators, Filter and window, or Dataset and
   classes step, with the settings you set there). The matrix then has a row
   per case and station and a column per recipe. *Run missing and stale*
   queues everything that can run; two run at a time and the others show
   *Queued* with their place. A running cell has one progress bar over its
   phases. A cell that cannot run says why and offers a button that goes to
   where it is put right. *Stop* ends everything; *Stop this run* ends the
   selected one. Select a cell and *Show log* to follow what its run writes.
   The *Activity* tab lists what ran, when, for how long and how it ended.
   You can also stay on a step: its *Run for this case* or *Run for every
   case* queues the same cells on the Runs tab and leaves you where you
   are.
6. **Compare.** **2. Waveforms → 6 · Comparison** draws any indicator or
   feature of all cases on one axis of days before the event (point at the
   plot to read the values on a day) and shows the cases on a map;
   **3. Machine learning → 4 · Results and comparison** lists the scores of
   a classification recipe for every case, with a baseline beside each.
   Results made under a warning (a sparse catalog, little data in the span)
   carry a ⚠ there too.

Home's *Overview* follows all of this: the next thing to do, with a button
to it, and a card per module whose steps say how far they are.

With only the built-in list, the Indicators and Features cells of step 5
wait for a full catalog, and Classification waits for Features. See
[The earthquake catalog](#the-earthquake-catalog), and read
[What the numbers mean](#what-the-numbers-mean-and-what-changed) before
drawing conclusions from a first study.

## Studies: the same analysis on several earthquakes

A **study** runs the same analyses on several earthquakes and puts the
results side by side. It is a folder: one file, `study.toml`, says what the
study is, and every result is written under the folder in a fixed place.

The **study card** in the sidebar starts a new study in a folder you
choose, opens an existing one (the folder holding `study.toml`), lists the
recent ones and closes the open one. *New study…* on a folder that already
holds a study offers to open it instead, and warns before using a folder
that is not empty. The last study is opened again at the next start; if it
cannot be, the window says why.

After *New study…* the **Set up the study** dialog asks for the catalog and
the waveform folders. The same dialog is reached later with *Study inputs…*
on the Cases step.

### The earthquake catalog

A study uses an earthquake catalog for two different things, and they need
different catalogs.

**Picking the earthquakes** works from the start, with no file: the
application ships a **built-in list** of the earthquakes of magnitude 5 and
above since 1990 around Türkiye (from USGS). The *Study inputs* row of the
Cases step says which list is in use and to what date. *Update…* brings the
built-in lists up to date over the network (the station list from the TDVMS
portal, the earthquakes from USGS) and keeps the newer copies in your
configuration folder.

**The Indicators and the Features calibration** count small earthquakes, so
the built-in list is far too sparse for them. While the study has no catalog
of its own, their cells on the Runs tab wait and say so. Give the study a
full catalog in one of two ways. Both are on **1. Catalog → Catalog and
area** (*Download a catalog…* and *Use my own file…* under the line that
says which catalog the study reads; the warning that a catalog is sparse has
*Download a fuller catalog…* too) and in the *Study inputs* row at the foot
of the Cases step:

- *Use my own file…*: an AFAD export as CSV, plain or `.gz`, with the choice
  of whether its times are UTC or Turkey time (*another offset…* takes any
  number of hours; AFAD exports are UTC). This is the route for AFAD data.
  At the time of writing, AFAD's public event web service returns only the
  latest 1,000 earthquakes, so the application cannot download a historic
  AFAD catalog for you: export the period from AFAD's website
  (deprem.afad.gov.tr) and choose the file.
- *Download a catalog…* (*Get the catalog…* on the Cases step): downloads
  the earthquakes around the study's cases
  from an FDSN event service into `<study>/catalog/`, with a record of the
  request beside the file, and makes it the study's catalog. The area and
  the period are proposed from the cases and can be changed. The service is
  USGS, or *Another FDSN event service…* whose address you give; check that
  service's terms yourself. The file is your own download: it is not shipped
  with the application. How far down in magnitude a service goes differs,
  and the dialog reports what the download holds when it ends. A catalog
  that stops near magnitude 4 is still too sparse for b-values.

**Added catalogs.** The Catalog step of *1. Catalog* keeps the catalogs you
download yourself. *Add a downloaded catalog…* (under *Source*) takes a file
from AFAD (an export with Date, Latitude, Longitude, Magnitude), from
Boğaziçi KOERI (the file with `tarih_saat`, `deprem_kodu`, `enlem`,
`boylam`, `xM`, …) or another CSV with time, place and magnitude, and pours
it into one catalog per agency in the application's data folder (on macOS
`~/Library/Application Support/sismokaos/sismokaos-gui/catalogs`). A later
download of the same agency adds only the earthquakes the catalog does not
hold yet: the same event id at a place within 20 km (KOERI's id is the
second of the origin time, which two distant earthquakes can share), or
failing that the same second and a place within 10 km. Before the catalog
changes, its previous state is kept beside it as `<agency>.previous.csv`,
and a line says how many were new and how many it held already. *Added
catalogs* then reads it like any other source, so an analysis can run on
what was added directly. Of a KOERI file the magnitude is `xM` (the largest
of its MD, ML, Mw, Ms, Mb; the type is the one it comes from), the times are
UTC, and the rows typed `Sm` (suspected quarry blasts: nearly all of them
in working hours) are left out and counted. A KOERI file can also be chosen
as *A catalog file* and is then read as it is. When the days chosen in the
step reach before or after the catalog's events, the step says so and points
to *Add a downloaded catalog…*.

Under the catalog's path the row says what the file holds: how many
earthquakes, over which dates, and **from about which magnitude**. That last
number is the magnitude 5% of the events lie at or below, so it tells how
far down the list really goes. When it is above 3 the row marks the catalog
as sparse, and the tools say what that means for them:

- a **Features** cell runs, with a warning: the calibration picks its quiet
  windows by avoiding the catalog's earthquakes, and with such a catalog it
  only avoids those of that size and larger; smaller local ones sit inside
  the "quiet" windows unseen. The warning is in the run's log and record;
- an **Indicators** cell runs, with a warning, when the recipe counts
  earthquakes from a completeness magnitude below where the catalog starts.
  More than 0.5 below, the warning says that the b-value lacks the
  earthquakes in between (a b-value from magnitude 1.3 cannot be had from a
  list that starts at 4.4) and what to do: raise the recipe's completeness
  magnitude, let it be estimated per case, or use a full catalog. The run
  is not held back, because a real catalog can be thin in places; what the
  numbers are worth is yours to judge.

A warning stays with the results: the cell shows ⚠ and says it on hover,
and in the scores (Results and comparison) those made under it carry the same mark.

**Place names.** Catalog files are read as UTF-8, or as the Turkish code
page (Windows-1254) when they are not UTF-8, so an AFAD export saved by a
spreadsheet keeps its ğ, ı, İ and ş. The USGS service itself replaces such
letters by "?" in the names of its older earthquakes ("13 km N of Do?anyol,
Turkey"), in every format it offers. The application puts them back, in the
built-in list and in what it downloads, from a list of place names
(GeoNames): the one place near the earthquake whose name fits. A name that
fits no place, or more than one, stays as the service gave it. A case made
before this was in place gets its letters back when the study is opened;
its folder keeps the name it had, so its runs stay with it.

When you use AFAD data, cite the Disaster and Emergency Management
Presidency (AFAD), Earthquake Department, as the source, as AFAD asks.

Changing the time offset after cases exist asks first, then reads the times
of the earthquake cases again from the catalog; a case that is not found in
the catalog keeps its time, and a banner says so. If the catalog file is not
where the study says it is, the row shows the path in red and *Add from
catalog…* is disabled with the reason.

### Waveforms

The Features recipes read continuous waveforms. A study gets them in two
ways, and both can be used together.

**Importing what you have.** *Waveforms…* on the Cases step (or the setup
dialog) lists the study's waveform folders. *Add folders…* picks one or
several folders at once (hold Ctrl or Shift); folders can also be dropped
onto the list from the file manager.

- Any layout works. A folder is scanned through its sub-folders, so a folder
  of station folders is added once, as the parent. Folders whose name starts
  with `_` or `.` are not entered.
- Accepted: **miniSEED 2**, as plain files or as zip archives of them. Other
  files are listed under *Skipped files…* with the reason, and are not used.
- **The file headers decide** which station and channels a file belongs to
  and which times it covers. Folder and file names are not trusted for that;
  a folder named differently from the station in its files is flagged.
- The scan runs as two jobs, a quick one and an exact one. Both can be
  stopped, and what was read is kept. A file that has not changed is not read
  again.
  - **The quick pass** reads only a few kilobytes of each file, however
    large: the directory of each zip and the first record of each file,
    which says which stations are there. Where a name carries a period
    (`…_ddMMyyyy_HHmmss_ddMMyyyy_HHmmss_…`, as the members of the TDVMS
    archives and the FDSN day files are named) and the first record agrees
    with it, that period becomes an **estimate** of what the file covers.
    The station is still read from the header, never from the name.
  - **The exact pass** reads every record header and gives the exact days
    covered, gaps included. It has to read through whole zip archives, so
    it is the slow part. It reads several files at the same time
    (*Settings → Files read at once*), starts with the stations your cases
    use, and shows in the Jobs panel how many gigabytes are done, the speed
    and the time left.
- **You do not have to wait for the exact pass.** Until a file has been read,
  its estimate stands in: the Cases step says *about N of M days in span —
  exact scan running*, and the Waveforms dialog marks the last day and the
  day count with ≈. The figures become exact by themselves as the scan gets
  to the files. An estimate knows nothing of gaps, and a name can be wrong
  about its period; the exact pass corrects both. A file whose name carries
  no period counts for the day it starts on until it has been read (*found:
  at least N…*).
- Exact results are also kept for you outside the study, in a **scan cache**:
  a second study on the same data, the same folder added again, or the data
  on another drive is not read a second time. *Settings → Clear scan cache*
  removes it; nothing of your data is touched.
- The dialog then has one row per station: network, channels, sample rate,
  first and last day, days with data, files, and where its **coordinates**
  come from: the station list, a StationXML file (*Load StationXML…*) or
  typed in (*Type coordinates…*). A station with no coordinates, mixed
  sample rates, or files shared with other stations is flagged. Before the
  exact pass has read a station's files, only the channel of each file's
  first record is listed.
- A folder that is already listed, or lies inside a listed one, is not added
  twice. Adding a parent of a listed folder replaces the listed one.
- New files in a listed folder are picked up when the Cases step is next
  shown; *Scan again* looks at once. A file rewritten in place under the
  same name is only noticed by *Scan again*.
- **A drive that is not connected.** A listed folder that is there but holds
  nothing now, or cannot be read (the mount point of an external drive that
  is unplugged, say), keeps everything the study knows about it: the dialog
  marks it *Not available now* and the cases keep their coverage. *Scan
  again* asks before it forgets what such a folder held.
- **The data moved** (another drive, another folder): select the folder and
  *Moved…*, and show where it is now. Nothing is scanned again, also when
  the new drive keeps file times more coarsely (FAT, exFAT). The same folder
  reached by two spellings (letter case on Windows and macOS, a link) is one
  folder and is not listed twice.
- Folders can be added, re-pointed and removed while a scan runs; the scan
  starts again on the new list.
- *Find earthquakes near these…* opens the add-case dialog limited to the
  selected stations; *Station coverage…* shows them on a map (below).

**Pulling with the Data step.** *Next: get waveforms →* on the Cases step
opens the Data step on a panel that lists the case's stations, what the
study has for the span and what is missing, and downloads the rest into
`<study>/downloads/` in one step (see
[Getting the waveforms of a case](#getting-the-waveforms-of-a-case)). A
TDVMS campaign or an FDSN pull started by hand while a study is open also
adds its download folder to the study's waveform folders, and the page says
so.

**How Features uses them.** A Features run reads only the files that overlap
the case's span, chosen by what the scan found in the headers. A file the
exact pass has not read yet is chosen by its estimate with a day of margin at
both ends, so a run started early may read a file more than it needed, and
leaves one out only if its name is wrong about its period by more than a
day; the run's log says how many files were taken that way. Such a run is
not marked stale when the exact pass later narrows the choice. If the
folders have not been scanned for a station, the run falls back to a
sub-folder named by the station code and to the dates in the file names: a
name that carries a period is taken by it, with a day of margin, and a file
whose name carries no date is always taken. For one station of one case,
*Choose folder…* on the Cases step names a folder outright; *Use the study's
folders* drops that choice.

A span is counted in the UTC days it touches, on the Cases, Data and Runs
pages alike: a span of 365 days that starts and ends at 14:00 touches 366.

### Cases

A **case** is one earthquake and the place it is studied from, or a
**reference date**: a date with no earthquake, studied the same way so it
can be read beside the earthquakes.

**Cases** is the first step of **2. Waveforms**. It has the buttons to add
cases at the top, the table of cases with the **map** (*Where*) under it,
and the selected case beside them, with the stations near its epicentre.
The selected case is the active case of the context bar above.

**Adding from the map.** *Add from the map* opens the [Map](#the-map):
earthquakes picked there, or ticked inside a drawn area, come back here with
*Add as cases →*, in a dialog that lists them with their names, spans and
the stations near each that were operating that day, to check before they
are added.

**Adding from the catalog.** *Add from catalog…* lists the earthquakes of
the study's catalog (or of the built-in list), largest first, with a map.

- **Filters**: a magnitude threshold; a text the place name must contain
  (capitals and Turkish letters do not matter: "izmir" finds İzmir, "dogan"
  finds Doğanyol); a first and a last day; a largest depth; **only near
  station(s)**, station codes separated by commas (completed as you type)
  with a distance, which keeps the earthquakes close to at least one of them
  and shows the nearest with its distance; and **only where my waveforms
  cover the span**, which keeps the earthquakes for which a station you have
  data of lies within the station distance and has data in the span (it
  says *estimated* while the exact scan is still running). *Stations I have
  data for* fills the station filter from your waveform folders.
- **The list** sorts by any column (click the heading). It shows the first
  500 rows of the current order and says so; *Show more* shows four times as
  many.
- **One earthquake.** Selecting it lists the stations within the distance
  you set, with distance and azimuth and, for each, what the study has of it
  in the span. The nearest three that have waveforms in the span start
  ticked, or simply the nearest three when none has; the number is *start
  with the nearest*. Set the **span** and *Add case*.
- **Several at once.** Select several rows with Ctrl or Shift, or Ctrl-click
  markers on the map. They share the span and the station rule, and a table
  below has one row per earthquake with what it would be added as: its name
  and its stations, both of which can be changed there (double-click). The
  button then reads *Add N cases*.
- *Add and keep open* adds what is chosen and leaves the dialog open with
  its filters, for the next ones. The filters, the span, the rule and the
  dialog's size are remembered per study.
- **Already in the study.** For a chosen earthquake that is already a case
  you decide: *leave them out* (the default), *replace them* (new span and
  stations, same results folder; finished runs show as stale where those
  changed) or *add them again as separate cases*.
- The dialog warns when a case would have no station (only the Indicators
  recipes run for it) and when the span starts before the catalog does.

*Add reference date…* takes a name, a date, and either the place and
stations of an existing case or coordinates of its own. It shows the same
station table and map, never starts with a station ticked whose data lies
outside the span, and warns when the span overlaps that of the case it
borrows its place from.

**The cases table** sorts by any column and remembers its widths and order
per study; the box above it filters by name, place, date or station (Ctrl+F
goes there). Two columns say at a glance what a case still needs: **Data**,
how many of its ticked stations have waveforms in its span (⚠ when some do
not), and **Runs**, how many of its runs are finished and current.

Several cases can be selected. *More* (also on a right click) then offers:
*Duplicate*, *Change the span…*, *Choose the stations by a rule…* (each case
gets the stations nearest to it that have data in its own span), *Get
waveforms for the N selected case(s)…*, *The study on disk…* and *Put back a
removed case*. *Remove* (or the Delete key) takes the selected cases out of
the study after saying how many finished runs leave the tables with them;
their folders stay on disk, and until the application is closed *More ▸ Put
back* brings a case back with its runs. Renaming a case keeps its folder and
its runs.

**Dropping files on the page.** A catalog (`.csv`, `.gz`) is offered as the
study's catalog, with its event count, dates and the magnitude it starts
from; a folder is offered as a waveform folder; a StationXML file gives
station coordinates. Anything else is named as not used.

**The selected case** shows below the table: its name, the **catalog zone**
the Indicators use (a circle around the epicentre, or a buffer around the
East Anatolian fault zone), the span, and the stations near the epicentre to
tick, each with a *Waveforms* column such as "found: 340 of 366 days in
span", with a small bar, or "not found". Click *Distance* or *Waveforms* to
order the stations; *Tick nearest with data* and *Untick all* do what they
say. A station that has data, but none of it in this case's span (it started
recording after the earthquake, say), reads "⚠ data, but none in the span
(it has 2020-06-27 to 2021-03-01)": a Features run on it could only fail, so
its cell on the Runs tab waits, and a new case never starts with such a
station ticked. A station with data on less than a tenth of the span's days
is marked "⚠ little of the span" and runs with that warning.

A change that would make finished runs of the case stale asks first and says
how many. If the study file cannot be saved, a banner says so and the page
goes back to what is saved; if the file was changed by something else, the
banner offers *Reload*. While this window does not hold the study (its
folder cannot be written, or another window has it open), the page says so
and its changing actions are disabled.

The button at the bottom right is the next step: *Next: get waveforms →*
while a ticked station has no waveforms in the span, *Next: recipes →* once
they all have. While the waveform folders are being read, *Show the scan*
opens the Jobs panel on it. *Station coverage…* opens a map of what a set of
stations covers (see [Maps and fault lines](#maps-and-fault-lines)).

### Runs

The **Runs** tab is Home's second tab. A **recipe** is one tool's saved
settings under a name. The same recipe on
every case is the same analysis. *New recipe* makes one for:

- **Indicators** (one run per case): the catalog events of the case's zone,
  from one window before the span up to, but not including, the earthquake;
  then the indicator table and figures of the Indicators step. The
  earthquake is looked up in the catalog, so it stays out of its own span
  even when the catalog's times are offset. With the completeness magnitude
  set to be estimated, it is estimated for each case (maximum curvature) and
  recorded.
- **Features** (one run per station): the feature extraction of the Features
  page on the station's waveform files of the case's span, with the chaos
  parameters calibrated for that station on the study's catalog. The
  settings come from a `config.json` saved on the Features steps; empty uses
  the defaults. Only the records of the span are read, up to the
  earthquake, and only one sensor of the station: the recipe's *Channels*
  setting names it, and left empty the run takes the only one there is, or
  the one with most data in the span and says so in a warning. If such a configuration names a calibration catalog of its
  own, the dialog asks which to use and the Runs tab shows the override.
- **Classification** (one run per station): the models of the Classification
  page on the feature table of a Features recipe, chosen from a list. The
  classes are ranges of days before the event, such as `1-30, 31-90`; each
  case's class table is made from them and its own event time, so one recipe
  fits every case, reference dates included. Creating a Classification
  recipe when the study has no Features recipe offers to add one first.

Recipes can also be saved from the tool steps: see
[Tool steps and the open study](#tool-steps-and-the-open-study).

The table under the matrix lists the selected recipe's settings by readable
name (the key used in `study.toml` is in the tooltip) and says for each
whether it is **fixed** across cases or **fitted per case**. *Edit recipe…*
changes them; a changed setting raises the recipe's revision, and the dialog
says first how many finished runs that makes stale. *Remove recipe* names
the recipes that depend on it before it goes.

The **matrix** has a row per case and station and a column per recipe. Each
cell is one of:

| cell | meaning |
|---|---|
| ✓ Done | run, for the recipe, the case and the inputs as they are now |
| ○ Missing | not run yet |
| ↻ Stale | run, but something it depended on has changed since (see below) |
| ✕ Failed | the last run ended with an error |
| ⏸ Waiting | cannot run yet; the reason names what is missing and where to put it right |
| ⋯ Queued | asked for, and waiting for a free slot; the number is its place in the queue |
| ◔ Running | a job is on it; the percentage is the job's progress |

A ⚠ beside *Done* means the run was made under something worth knowing (a
sparse catalog, a station with little data in the span); point at the cell,
or select it, to read what.

Select a cell to read its reason under the matrix. A waiting cell has a
button that goes to the fix: *Go to Cases* (no catalog, no stations, no
waveforms, or none in the span), *Edit recipe…*, or *Select the cell it
needs* (a classification waiting for its features). A failed cell has the
same button when the remedy is known: *Go to Cases* when the station had
too little data in the span to calibrate on, *Edit recipe…* when the
catalog's earthquakes left no quiet windows.

- *Run missing and stale* puts those cells in the queue and goes on to the
  cells they unblock. Two run at a time (the number is *Runs at the same
  time* on the Settings page); the others show *Queued*, also a
  classification that waits for its features in the same batch.
- *Run the selected cell* runs one, through the same queue: started while
  every slot is taken, it waits its turn instead of running beside the
  others. For a cell that already has a finished run it asks first. The
  same button reads *Stop this run* on a running cell, which stops that run
  and leaves the others and the queue alone, and *Take out of the queue* on
  a queued one, which is then what it was before.
- *Stop* cancels the runs this page started and empties the queue.
- **Several cells.** Ctrl and Shift clicks, or Ctrl+A, select several cells;
  the button then runs or stops them together, after a question that states
  how many and how much temporary space they need.
- **Menus.** A right click (or the Menu key) on a cell offers *Run* or *Run
  again…*, *Stop this run*, *Recalibrate*, *Show log*, *Open folder*, *Copy
  the folder's path* and *Go to Cases*; on a row's name, *Run this row* and
  *Run this case*; on a column's heading, *Run this recipe on every row*,
  *Edit recipe…*, *Duplicate recipe…* and *Remove recipe…*.
- The line above the matrix says how many cells run and how many wait and,
  for a batch, when it started and how many of its cells are done; once a
  run of the batch has ended it adds about how long the rest will take.
- A running cell says for how long it has run; a finished one when its last
  run ended and how long it took. Times are this computer's local time.
- *Show log* opens what the cell's run wrote, and follows a running one (see
  below); *Open folder* shows its files.
- The box above the matrix shows only the rows whose case or station
  contains a text, and the list beside it only the rows with a failed or
  waiting cell, with a cell that is not done, or that are running or queued.

**Activity.** The *Activity* tab beside the recipe's settings lists what
ran: when it ended, the case, the station, the recipe, how it ended, how
long it took and, for a failure, why. It is read from the run folders, so it
also shows what happened while you were away. A run that was stopped leaves
nothing on disk and so does not appear.

**The log window** shows `run.log`. *Follow* keeps the view at the end while
the run writes; scrolling up to read unticks it. It has a box to find a word
(Enter goes to the next place), *Refresh*, *Copy* (the selection, or all of
it) and *Open in editor*.

**Disk space.** A Features run unpacks the zip archives it reads, which can
be many gigabytes. Before runs start, the page adds up what the chosen
archives unpack to for the runs that would be at work together and compares
it with the free space on the study's disk. When it does not fit, the runs
are not started and the line says both figures; when it would take most of
what is free, it asks first. A queued cell is checked again when its turn
comes.

**Study on disk…** (above the matrix, and under *More* on the Cases step)
measures the study's folder: one line per result folder with its size, and
what is in use by a run, what is a result, what is a kept calibration and
what is a **leftover**: the working folder of a run that did not end, the
files of a failed run, unpacked archives, results of cases, stations or
recipes no longer in the study. *Clean up leftovers…* lists exactly what
would be removed, with sizes, and removes it after you confirm. Finished
results, kept calibrations and anything of a run that is queued or going on
are left alone.

While this window does not hold the study, nothing can be started or queued;
the line above the matrix says why. The runs themselves refuse as well when
another running copy of the application holds the study.

Unpacked archives and working folders belong to one run. Another run, and
*Clean up leftovers…*, leave alone what a run at work is using and a
finished result that still waits in its `.tmp` to be put in place.

**One progress bar per run.** A Features run goes through up to three
phases: *Unpacking the archives* (when the station's files are zips; done
once for the whole run), *Calibrating chaos parameters on quiet periods*,
and *Extracting features*. The bar covers all of them and never starts
again: the job's row and the cell's tooltip say which phase it is in ("2/3
Calibrating … · 1200/5600 records · about 4 min left in this phase"). The
phases have fixed shares of the bar, 5, 10 and 85 of 100, a rough guess at
their cost on real station data, not a measurement of the run in front of
you; the time left is that of the current phase, from its own pace. A phase
that does not happen (no archives, a calibration that is reused) is left
out and the others are numbered anew. A Classification run likewise has one
bar over its steps, and a step that trains several models moves through its
share model by model.

**A calibration is kept.** The calibration is a pass over all the station's
data, so a Features run keeps it as soon as it is made, beside its result
folder in `<folder>.calibration/`, also when the run is then stopped or
fails in the extraction. The next run of the same cell uses it again and
skips that phase, but only if everything it depends on is the same: the
waveform files read, the catalog (its content and time offset), the
station's position, the span, and the settings that enter the calibration
(sample rate, filter band, window length, sample entropy radius, and the
calibration settings). Otherwise it calibrates again, and the run's log
says what changed ("Calibration redone: the catalog changed"). *Recalibrate*
beside *Run the selected cell* makes it anew whatever is kept. A calibration
is never shared with another case, station or recipe; the latest two are
kept. The finished run's record says which calibration it used and whether
it was reused, and the values are under *Fitted per case* on the Comparison step as
before. The unpacked archives are not kept between runs: a restarted run
unpacks again.

**A run never damages a finished one.** It works in a folder beside the
result, `<folder>.tmp`, and takes the result's place only when it finishes.
A stopped run leaves nothing. A failed run is kept as `<folder>.failed` with
its log and the error, until the next attempt; the earlier finished run stays
valid, with a note that a later run failed.

**What makes a run stale:**

| | goes stale when |
|---|---|
| every tool | its recipe is edited |
| Indicators | the case's time, place, span or zone changes; the catalog's time offset changes; the catalog file changes |
| Features | the case's time or span, or the station, changes; the catalog's time offset changes; the catalog file changes (the calibration reads it); the waveform files for the span change (new or replaced files) |
| Classification | the case's time or the station changes; the features it was trained on are run again or are no longer current |

A change of the zone does not touch Features or Classification. A run made
with an earlier version of the application reads as stale and says so: run
it again. With version 0.4 that is every earlier run, once, because what a
run reads and how times are read changed; see
[What the numbers mean](#what-the-numbers-mean-and-what-changed). Whether
the waveform files changed is judged by their name, size and content, not by
their dates, so data copied to another drive, or restored with other dates,
does not make runs stale or a calibration be made again. The content is
taken from what a scan or a run has read of a file: a file replaced by
another of the same name and size is noticed by a cell only after *Scan
again*, or a run, has read it.

A finished run whose result could not take its folder's place, because a
file of the old result was open in another program, is kept: the message
names the file, and the next *Run* puts the finished result in place instead
of computing it again.

For Features, "the waveform files change" is judged on files the exact scan
has read. A new file that is only estimated to overlap the span does not
make a run stale until the scan has read it and it does; and a run that was
started before the exact scan finished, and so read a file more than the
span turned out to need, stays valid.

**Keyboard.** In the matrix the arrow keys, Home and End move the selection,
Enter or Space runs the cell (or does its fix), Ctrl+A selects every cell,
the Menu key opens the cell's menu, and a double-click opens its folder.

### Compare

The comparison is in two places, over one read of the runs: the **series**
are the last step of the waveforms (**2. Waveforms → 6 · Comparison**), the
**scores** the last step of machine learning (**3. Machine learning → 4 ·
Results and comparison**, above the experiments).

**Scores**: for a classification recipe, one row per case and station
with the magnitude, the station's distance, the **best model** (the one with
the highest F1 on the validation days), and its **F1 and AUC on the test
days**. Beside each is the same number for the **baseline**: the best of the
machine-learning baseline step (logistic regression and the SVMs),
chosen on the validation days the same way; and the difference. The upper
bar is the model, the lower the baseline. Click a column heading to sort. A
row whose run is missing, stale or failed says so and shows no number. A
row made under a warning carries ⚠; point at a row to read its values, its
baseline and the warnings in full. *Export table…* writes the rows as CSV
(with a `warnings` column), and *Copy table* puts them on the clipboard,
separated by tabs, ready to paste into a spreadsheet.

**Series** (the Comparison step): choose an indicators or a features recipe and a
column. Every case is drawn on one axis of **days before its event**, the
event at zero on the right; reference dates are dashed. An indicator window
is placed at its end; a feature column is the median of each day. The legend
is always there; with four series or fewer the names also stand at the line
ends. At most eight series are drawn; with more, the *Series* button chooses
which. A finished run that cannot be drawn is named with the reason.
**Point at the plot** to read every series on a day: a guide follows the
pointer to the nearest day with a value and lists the values. With the plot
selected, Left and Right move the guide point by point and Escape removes
it. A click on a name in the legend hides or shows that series. *Export
figure…* writes a PNG or an SVG, always on a white background.

**Where** (beside the series): a map of the cases, each in the colour of its series. The
panel folds away and stays folded.

**Fitted per case** (under *Where*): what each case fitted for itself in the chosen
series recipe (the estimated completeness magnitude, the number of events in
the zone, the calibrated chaos parameters), so differences in setup are in
view next to the results.

Exports go to `<study>/exports/` unless you choose another place, and the
note that follows an export has links to open the file and its folder.
Numbers in exported files use a decimal point. The page remembers per study
which recipes and column were chosen and which series are hidden. While
results are being read the page says so, and *Read again* appears when a
run could not be read.

**Keyboard.** In the score table Left and Right choose the column to sort
by, Space reverses the order, Up and Down move the row, and Enter or a
double-click opens the row's run folder.

### Maps and fault lines

| where | what it shows |
|---|---|
| **Map** page | the catalog's earthquakes (built-in list or the study's), the AFAD stations as they were operating on the date of the time bar, faults and countries; see [The map](#the-map) |
| Cases step | every case; the selected one in colour with its catalog zone and labelled stations, the others dimmed. A row and its marker select each other. *All cases* and *This case* set the view. A ticked station outside the zone is marked "!" |
| *Add from catalog…* | before a choice, the listed earthquakes (click one to select it); with the station filter on, the area those stations cover; after a choice, the epicentre, the zone and the candidate stations with distances (click one to tick it) |
| Comparison step, *Where* | the cases in their series colours |
| *Station coverage…* (Cases step, Waveforms dialog) | the area within a distance of a set of stations, and which earthquakes of at least a magnitude fall inside it, with the count in a sentence. The stations are those with waveforms in the study's folders, those ticked in the cases, or those selected in the Waveforms dialog |
| Data step, *Map* tab | every station the TDVMS portal lists as a dot, the ones chosen for download as labelled triangles, and, when the page was opened from a case, its epicentre and zone. Click a station to choose it or take it out |

Stations are told apart by shape as well as colour: filled (in use), hollow
(a candidate), hollow with a core (a candidate with waveforms), struck
through (in use, no waveforms), and a warning triangle with "!" (in use,
outside the zone). The legend under each map says which is which.

**The fault lines are not an active fault map.** They are the crustal fault
sources of the European Fault-Source Model 2020 (EFSM20), a simplified set
of sources made for seismic hazard models; the maps label them *Seismogenic
fault sources, EFSM20 (hazard model)*. They carry no fault names and are
sparse in places (the central Anatolian interior, for one). For detail, load
your own fault shapefile on the Figures step; its maps then
draw it. The MTA active fault map is not
shipped: MTA reserves all rights to it and sells the data. If you have a
copy as GeoJSON (LineStrings with `ad`, `segment`, `sinif`, `aktivite`,
`kayma`, `deprem_tarihi`, `deprem_mag`, `duzlem`, `dogrultu`,
`uzunluk_km`), choose it in **Settings → Map**: the Map page then draws it
instead of EFSM20 and credits it; a file that cannot be read is named there
and EFSM20 stays. The province outlines are Natural Earth's (public
domain). Country outlines
are from Natural Earth and do not necessarily depict accepted national
boundaries.

### Tool steps and the open study

The tool steps (Catalog and area, Sub-regions, Indicators, Filter and
window, Chaos features, Figures and the four machine-learning steps) keep
their own inputs, so they can be used with no study. When a study is open,
the tick *Use the inputs of the study* at the top of each is the switch
between the two: ticked, the step takes the earthquake catalog and its time
offset from the study and, for the active case and station of the context
bar, the place, the station and its waveform folder; unticked, the step
works on the files you give it. The fields are filled again when the study
changes, another case or station is chosen in the bar, or another study is
opened.

*Save as study recipe…* on the Indicators, Filter and window and Dataset and
classes steps saves the current settings under a name as a recipe of the
study, to be run on every case from the Runs tab; their *Run for this case*
and *Run for every case* do that without leaving the step. The Early warning
page does not follow the study.

### Moving a study

Paths inside the study folder, and paths beside it under a common folder,
are stored relative, so a study and its data can move together to another
disk. Other paths are stored as they are. When a study is opened and one of
its inputs is not where it was (the catalog, the station list, a waveform
folder, a fault file), the application asks once, with *Locate…* and *Skip*:
show where it is now, and everything else that moved with it is found from
that one answer. Waveform folders keep their index, so nothing is scanned
again.

### What a study writes

```
<study>/study.toml
<study>/waveforms.index.json                      what the waveform folders hold
<study>/catalog/                                  catalogs downloaded with "Get the catalog…", each with a .provenance.json
<study>/exports/                                  tables and figures exported from the Comparison and Results steps
<study>/<case>/_case/indicators/<recipe>/         catalog.csv, Deprem_Analiz_Grafikleri_*/, run.json, run.log
<study>/<case>/<STATION>/features/<recipe>/       the Features steps' outputs, run.json, run.log
<study>/<case>/<STATION>/classification/<recipe>/ results/…/models/experiments.csv, run.json, run.log
```

Also there: `<study>/downloads/` (what the Data step fetched for the study)
and `.study.lock` while the study is open.

A run folder may have a `.tmp` (a run at work), a `.failed` (the last failed
attempt) or, for Features, a `.calibration` (the kept calibrations) beside
it. *Study on disk…* on the Runs tab shows what all of it takes. The tools'
own files are unchanged. `run.json`
records the recipe revision and settings, what of the case the run depended
on, the inputs with their SHA-256, the application version, start and end
times, how the run ended, and the values the case fitted.

`study.toml` can be edited by hand while the study is closed; its layout is
described at the top of `src/study/study.h`. Comments and keys the
application does not know are not kept when it next saves the file.

## What the numbers mean and what changed

Read this before comparing results between cases, with an earlier version,
or with the original command-line tools.

**Times.** Every time the application reads or shows is UTC. A time in a
catalog that carries no zone is taken as UTC, on any computer, whatever time
zone the computer is set to; the study's *times in …* choice then says
whether the file's clock is UTC or ahead of it (Turkey time, +3) and is
applied once, the same way for every tool. Earlier versions read a zone-less
time in the computer's own zone, which on a computer set to Turkey time
moved every such event three hours.

**The earthquake stays out of its own span.** The span of a case ends at the
earthquake and does not include it. The earthquake is looked up in the
study's catalog also when the case was picked from another list (the
built-in one, say) or the catalog's clock is off: the largest event within
15 hours, about a degree and a magnitude unit of the case counts as the
earthquake. If none matches and a large event sits within the 15 hours
before the case's time, the span is cut at that event and the run carries a
warning.

**Features read the span, and one sensor.**

- A Features run of a study reads only the records of the case's span: from
  the span's start to the earthquake. The **calibration** of the chaos
  parameters therefore sees only what came before the earthquake, never the
  aftershocks. Earlier versions read whole files, and with three-week
  archives that included up to three weeks after it. On the Features steps
  itself the whole folder is read unless you give *Read from (UTC)* and
  *Read up to (UTC)*. The span is half-open: data at the span's start is
  read, data at the earthquake's time is not.
- A station's files can hold more than one sensor (a broadband and an
  accelerometer, or two location codes). One is read: the one named in the
  recipe's *Channels* setting (a list of the sensors the study's waveform
  folders hold for its stations, which also takes a typed value such as
  `HH`); else the only one there is; else the one with the most data in the
  span, with a warning that says which were left out.
  Earlier versions wrote all of them into the same series when their sample
  rates agreed, which gave a mixture of the two.

**Classification counts no window that ends after the earthquake** as
"before" it, and takes the window length from the features it is trained
on. Earlier versions cut by the hour in which a window started, so an
earthquake in the first minutes of an hour left a few windows holding the
shaking in the first class.

**Runs made before these changes are stale once**, for all three tools, each
with its reason on the cell:

- Features: "made by an earlier version, which read the whole waveform files
  (also what they hold after the earthquake) and every sensor in them:
  features are now limited to the case's span and to one sensor of the
  station". Its kept calibration is not used again.
- Indicators: "made by an earlier version: times in the catalog are now read
  as UTC whatever this computer's time zone, and the earthquake itself is
  kept out of the span whichever catalog it was picked from".
- Classification: "made by an earlier version: windows that end after the
  earthquake are no longer counted as before it, and the window length is
  taken from the features run".

Run them again; do not set old and new numbers side by side.

**A sparse catalog limits what can be said.** The built-in list (magnitude 5
and above) is for picking earthquakes only. A catalog downloaded from USGS
usually starts near magnitude 4 in this region: the row under the catalog on
the Cases step says from about which magnitude a file really goes. With such
a catalog the Features calibration avoids only the earthquakes it lists, so
smaller local ones sit unseen inside its "quiet" windows (the run carries a
warning), and so do the Indicators when the recipe counts from a
completeness magnitude below where the catalog starts. For b-values and the like,
use a full catalog: an AFAD export. AFAD's public event web service returns
only the latest 1,000 earthquakes, so the period has to be exported from
AFAD's website by hand; cite AFAD as the source when you use its data.

**Warnings travel with the results.** A run made under a sparse catalog,
with little data in the span, with a sensor chosen for you or with the span
cut at a large event shows ⚠ on its cell, in its log and record, and on the
scores table (3. Machine learning → Results and comparison) beside every score that rests on it.

**Coverage figures** ("340 of 366 days in span") count the UTC days of the
span on which the station has any data, out of the UTC days the span
touches. Until the exact scan has read a file they are estimates from its
name and say *about* or *at least*.

**Place names** with Turkish letters are restored from a list of place names
(GeoNames), because the USGS service returns them with "?" in place of ğ, ı,
İ and ş for its older earthquakes. A name is only changed when exactly one
place near the earthquake fits.

**Fault lines on the maps** are the fault sources of a hazard model
(EFSM20), not an active fault map; see
[Maps and fault lines](#maps-and-fault-lines). The EAFZ catalog zone of the
Indicators is defined by other traces (GEM), unchanged from earlier
versions.

**Scores** (3. Machine learning → Results and comparison) are the test-day F1 and AUC of the model that
did best on the validation days, beside the same for the best of the
baseline step. A class with only one or two days gets no test day, and its
scores can then be missing.

## The map

The **Map** page shows the earthquakes and the stations together: the
earthquakes of the study's catalog (or of the built-in list while the study
has none, or no study is open), the AFAD stations, the fault sources, the
country outlines and, with the *Provinces* chip, the 81 provinces of Turkey
(their names appear when you zoom in); each layer has a chip to switch it
off, and *M ≥* hides the smaller earthquakes. With your own copy of the MTA
active fault map set in **Settings → Map**, the faults are MTA's, drawn by
activity (surface rupture thick, Holocene solid, Quaternary dashed, possible
Quaternary dotted); click a fault for its name, segment, activity, slip type,
last earthquake, plane, strike and length.

- **Pick one by one**: click an earthquake to select it (again to let it
  go). The selected earthquakes are listed under the map; *Add as cases →*
  makes each a case of the study on the Cases step, where the stations near
  it that were operating that day are offered. Click a **station** for its
  card: code, network, position, whether it was operating on the date of the
  time bar and its operating periods, and with a study open the dates of its
  waveforms and the cases that tick it. Its buttons open **Data** (the
  station to download), **Filter and window** (the station of the active
  case, or the Station field without a study), **Classification** (through
  the active case; only with a study and a case that ticks it) and **Early
  warning** (the station added to the live streams).
- **An area**: *Rectangle* (drag), *Circle* (press at the centre and drag the
  radius, shown in km), *Polygon* (click the corners; double-click or click
  the first corner to close it, *Undo vertex* or Backspace removes the last,
  Esc starts again) or *Province* (click provinces to add or remove them;
  the area is their union, e.g. "Elazığ + Malatya"). The right button pans
  while drawing. The card under the map says what the area is and lists the
  earthquakes inside the shape (not just its box); tick some to add them as
  cases, or *Use as catalog filter →* to keep only the events of the area on
  the Catalog and area step (and so in the Indicators and the Density maps).
- **The time bar** under the map plays the catalog: the histogram counts
  the earthquakes per year, the slider sets the date, *Shown* how far back
  from it the earthquakes are drawn (the last three months in orange) and
  *Speed* how fast it plays. Stations are drawn as they were operating on
  that date (from AFAD's station page); a hollow triangle is a station whose
  operating dates are not known.

The map works without a study; *Add as cases →* then offers to start one.

## Data: TDVMS campaigns and FDSN pulls

The **Data** step (**2. Waveforms → 2 · Data**) is the AFAD/TDVMS download
tool (the former `tdvms` command line) with the same files, so a campaign
started on the command line can be continued here and the other way round,
as long as the two do not run at the same time. It is the second step of a
study's waveforms, but works without a study.

**For a study, start at
[Getting the waveforms of a case](#getting-the-waveforms-of-a-case):** one
panel downloads what a case is missing, and the rest of this section, on
campaigns, is only needed for downloads planned by hand. With a study open,
the folder a campaign or an FDSN pull downloads into becomes one of the
study's waveform folders, and the page says so. A button that is disabled
has a line near it saying why.

### How TDVMS downloads work

TDVMS does not serve data directly. You request a station and a time window
on the portal, giving an e-mail address; some time later a mail arrives with
a download link; the link expires. The portal accepts a limited number of
open requests per address. The application turns this into a campaign:

- A **campaign** is a folder with a **ledger** (`ledger.jsonl`), the list of
  **chunks**: one per station and time window, with a state.
- Chunk states: `pending` (not yet requested), `submitted` (requested,
  waiting for the mail), `fetched` (archive downloaded and verified),
  `nodata` (the portal said there is nothing for that window), `failed`
  (gave up after retries), `retired` (the station stopped answering and its
  remaining chunks were set aside), `claimed` (a request in flight; put back
  to pending if the run dies).
- **Slots** are the addresses the campaign requests with. From one mailbox
  address such as `you@gmail.com`, the application uses the plus-addresses
  `you+a1@gmail.com`, `you+a2@…`, one per slot, so that every reply can be
  matched to its request. All of them land in the same inbox.
- A **run** repeats one cycle: read the inbox and download the links that
  arrived (*reap*), free slots whose requests are stale (*reclaim*), set
  aside stations that keep failing (*retire*), and submit new requests into
  free slots (*submit*). Downloads are verified (an expired link, an empty
  zip and a "no data" notice are all recognised) and filed as
  `<raw>/<STATION>/<STATION>_<date>.zip`.

### Setting up

1. **Folder with the campaigns.** Choose or type the folder that holds your
   campaigns (the *…* button). Each campaign is a sub-folder under `campaigns/`;
   old flat layouts (`<name>_ledger.jsonl` beside `<name>_raw/`) are found
   too.
2. **Mailbox…** Enter the IMAP host, user and password of the mailbox the
   portal will write to. For Gmail this is an *app password*, not the account
   password. Once saved, the password is never shown again: the field says
   so and stays empty, and leaving it empty keeps the saved one. *Check
   login* logs in once and reports how many messages the inbox holds. The
   dialog also sets the default number of slots and an optional notification
   target: an ntfy topic URL
   (`https://ntfy.sh/your-topic`), or `desktop` for a system notification
   when a run needs attention. The values are written to `mailbox.env` and
   `settings.env` in the config directory, readable by you only.
3. **New campaign…** Give it a name (lowercase letters, digits, `-`, `_`)
   and, if the archives should go to another disk, the download folder; the
   campaign folder is linked to it.

### Planning

*Plan station…* adds chunks: a station code, the first day, the window
length in days and the spacing between windows (every N days, or *cover the
whole period* for back-to-back windows). *Check that the portal lists the
station* asks TDVMS whether the code exists and shows the network and
instrument (a strong-motion accelerometer is flagged). The dialog warns if an
earlier campaign already covered the station. Plan as many stations as you
like; the chunk table shows them with their states.

*Refresh catalogs* downloads the current station list from the portal and
the M5+ events from USGS, used by the plan dialog and the coverage view.

### When a station was operating

The application ships, for about 1,200 of the stations it lists, the dates
AFAD's station page gives for each: when it was **opened** and, if it has
been, when it was **closed**. They are used to rule out what cannot be
there:

- when a case is added, a station that was not operating on any day of the
  span is never ticked to start with, and its row reads "⚠ not operating in
  the span: opened 2019-08-01" (or "closed …");
- the panel *Get the waveforms* does not ask for days before a station
  opened or after it closed. The row says how many days were left out, and
  "nothing: not operating in the span …" when none remain;
- on the maps such a station is drawn struck through or faint, and its tip
  gives the dates.

The dates say when a station existed. They do **not** say it has data: a
station can be open for years and have nothing for a given month. What the
study's folders hold stays the measure of that. A station with no dates
(those AFAD's page does not list, most of them of the TK and KO networks)
is never held back.

*Station dates…* on the Data step fetches the dates again, for the stations
that have none or for all. AFAD's page answers one station per request, and
the application waits a second and a half between them, so a full refresh
takes about half an hour; it can be stopped in the Jobs panel and keeps
what it learned. The dates are read from the services behind AFAD's web
page, which are not a published interface: if the page changes, the refresh
fails with a message and the shipped dates stay in use.

### Running

Set the **Address** (the mailbox user, usually), the number of **Slots** and
the **Interval** between cycles, then *Fetch*. The run appears in the Jobs
panel (*Show in the Jobs panel* opens it) and the status area shows each
cycle. Options:

- *stop when every chunk has an outcome*: the run ends by itself when
  nothing is pending or submitted.
- *one cycle only*: do one reap/reclaim/retire/submit pass and stop.
- *dry run*: read the mailbox and plan, but flag no mail and submit nothing.

*Stop* ends the run after the current cycle. A run keeps a lock on the
ledger; if another process (or another copy of the application) holds it,
the table says so.

**Chunk table.** Filter by state with the drop-down. Select chunks and *Reset
to pending* (also on the right-click menu) to request them again, for
example after a `failed`. **Ingest archive…** files an archive you obtained
by other means against the chunk whose window it matches, and asks before
overwriting one that is already there.

### Coverage

The **Coverage** tab reads the headers of every miniSEED record in the
downloaded archives (never the samples) and shows, per station and channel,
how much of the requested time is actually covered and where the gaps are.
The timeline colours each bucket full, partial, gap, no data or pending.
Select a channel to list its gaps of a second or more. Results are cached
per archive in `<raw>/.coverage.json`; *ignore the cache* rereads
everything.

### FDSN

The **FDSN** tab pulls whole UTC days of one station from an FDSN dataselect
service (KOERI, `http://eida.koeri.boun.edu.tr`, by default) into the
campaign, for data the TDVMS portal does not have. Give the station,
network, channel pattern (`BH?`), the first day and the day after the last,
and *Fetch*. Each day is a row in its own ledger (`fdsn.jsonl` in the
campaign) with the same states; days already on disk are adopted, failed
days can be put back with *put this station's failed days back first*, and
*only add the days, do not fetch* plans without downloading. Files are named
like TDVMS archive members so the Features steps reads them the same way.
While the station is empty or the period ends before it starts, *Fetch* is
disabled and a line under the form says why.

### Getting the waveforms of a case

With a study open, *Next: get waveforms →* on the Cases step (or *Get
waveforms for the N selected case(s)…* under *More*) opens this page on a
panel, **Get waveforms for** the case, and folds everything else on the page
under *All downloads (advanced)*. You do not need to know what a campaign
is to use it.

The table has one row per station:

| column | what it says |
|---|---|
| *In the study* | how many days of the span the study's waveform folders hold for the station, counted as on the Cases step and the Runs tab ("about" or "at least" while the exact scan has not read the files) |
| *Get it from* | where the missing days are asked for: *AFAD portal*, *FDSN service*, or *Do not download* |
| *Still to get* | the days that are missing and how many new requests that makes |
| *Download* | how far the requests are, and for a failure the reason |

**Where a station is asked for.** A station that AFAD's portal lists with an
instrument is asked for there, in requests of 21 days that AFAD answers by
e-mail. Any other station is asked for, day by day, at the FDSN service of
the FDSN form (KOERI by default), with the form's channel pattern. The
choice can be changed per station.

Under the table the panel says how many requests and days that is, roughly
how large (a rough figure: what this download has fetched per day so far,
or a fixed guess before anything was fetched), how much is free on the
study's disk, and where the files go. It refuses when the disk is clearly
too small.

*Download the missing data* then does it all: it writes the requests for
every station, files what arrives under the study's folder
(`<study>/downloads/`), adds that folder to the study's waveform folders and
starts the transfers as jobs. The table follows the requests; the full log
is in the Jobs panel. *Stop* stops the transfers; what was not fetched stays
asked for and is taken up when you press the button again. For several
cases at once, each station is asked only for the days that the spans of
its own cases need, each day once.

**The mailbox.** AFAD's portal does not hand out files directly: it e-mails
a link for each request, and the application reads those e-mails from a
mailbox you set up once (see [Setting up](#setting-up)). Without one, the
panel says so and offers *Set up the mailbox…*; stations from the FDSN
service are downloaded meanwhile and the AFAD requests wait. The mailbox
address and the request addresses made from it are shown masked on this
page and in the job logs, so that a screenshot or a pasted log does not
give them away.

**When it ends** the panel says how. Failed requests are named per station
with the reason, and *Retry failed* asks for them again. *Back to Cases*
returns to the case, whose Waveforms column shows the new files once the
study has read them; *Next: recipes →* goes on to the Runs tab. A study
with requests still open shows *An unfinished download of this study* with
*Resume the download* when the page is next opened; nothing is asked for
twice.

A transfer that breaks off part way is not kept as a file: the day or the
archive is fetched again, and for an AFAD archive without a new request to
the portal. A day whose answer is not miniSEED fails by itself and does not
hold up the rest.

While this window does not hold the study (its folder cannot be written),
nothing is downloaded into it and the button says why.

### The station map

Without a study, *Next: get waveforms →* is not there, and the page works as
described above: a bar *Waveforms wanted* appears for stations chosen on the
map, with *Plan from AFAD…* (which needs a campaign; the line under the
buttons says so when none is open) and *Fill the FDSN form*.

The **Map** tab shows every station the TDVMS portal lists as a dot; rest
the pointer on one to read its network, its instruments and when it was
operating. The stations chosen
for download are labelled triangles, and a case the page was opened from is
drawn with its catalog zone. Click a station to choose it or take it out;
the panel, the bar and the FDSN form follow. A station typed in the FDSN
form or picked in the plan dialog shows as chosen. Codes the portal does not
list are named under the map.

## Filter and window, Chaos features: feature extraction

Two steps of **2. Waveforms** over one set of settings: **3 · Filter and
window** (the station, the period read, the filter, the windows and the
bands; *Show an hour* draws the first hour of the signal with the settings
shown) and **4 · Chaos features** (the chaos parameters, their calibration
on quiet periods, and the run). Together they turn a folder of miniSEED for
one station into a table of features per time window, the input of the
classification. It follows the
design of `sismokaos-cli` (the current chaos parameters) and writes the file
formats of the Python tool. With a study open, the bar at the top can fill
the inputs from a case and station of the study, and *Save as study recipe…*
turns the settings shown into a recipe (see [Tool steps and the open
study](#tool-steps-and-the-open-study)).

### Inputs

- **Waveform folder**: the miniSEED files of one station, E, N and Z
  components, any mix of files; zip archives in the folder are unpacked for
  the run. Files that are not miniSEED (catalogs, notes) are skipped.
  A TDVMS campaign's `raw/<STATION>` folder or an FDSN day folder works
  directly.
- **Output directory**: where the results go; defaults to `results` under
  the waveform folder when left empty.
- **Config**: a `config.json`. *Load…* reads one in either layout (the Rust
  tool's keys or the Python tool's upper-case keys), *Save* writes the
  settings currently shown. Without a config file the defaults are used.
- **Read from (UTC)** and **Read up to (UTC)**, both optional, as a date or
  a date and time (`2020-01-24` or `2020-01-24T17:55:00`): only data
  recorded at or after the first and before the second is read, also for the
  calibration. Left empty, the whole folder is read. A study's Features
  recipes set them to the case's span by themselves.
- **Channels**, optional: which sensor of the station to read when its files
  hold more than one: the first two letters of the channel code, such as
  `HH` (broadband) or `HN` (accelerometer), with a location code in front
  when needed (`00.HH`). Left empty, the only one is read, or the one with
  the most data, with a warning naming the ones left out. Two sensors are
  never mixed into one series.

### Settings

The editor on the left has four groups.

**Run.** The station code (a label in the outputs), the sampling rate after
decimation (the native rate must be a whole multiple; a warning says when it
is not), window and step in seconds, STA and LTA lengths, the bandpass
corners, the spectral split frequency, and *chaos features only* to compute
just the fifteen chaotic features and write them to a separate file.

**Chaos features.** The embedding delay tau, the embedding dimension, Wolf's
evolve steps, the minimum samples, the mean period, the Rosenstein rise
interval and horizon, and the sample-entropy `m` and `r`. In a full run,
tau, dimension, mean period and the sample-entropy tolerances are
*calibrated* from the data (next group) and these values are only the
starting point; the calibrated ones are written to the outputs.

**Calibration on quiet periods.** The chaos parameters are estimated on
windows without earthquakes. For that the application needs the AFAD
earthquake catalog (a CSV or `.csv.gz` export, which you point it at) and
the station's position: either from a station list (the AFAD list embedded
in the application is used when the field is empty) or typed in directly.
Events within *maximum distance* and above *minimum magnitude* exclude the
time from *seconds before* the origin until the coda has died down (the
larger of *minimum seconds after* and *coda factor* times the Lee coda
duration). Of the remaining gap-free windows, *quiet windows sampled* are
drawn at random (the *seed* makes it repeatable) and the loudest, beyond
*loudness factor* times the median, are dropped per component. Tau is the
first minimum of the average mutual information (up to *maximum tau*), the
dimension comes from false nearest neighbours (up to *maximum dimension*),
the mean period from the mean frequency; the run uses the medians.

**Bands.** Optional. Each row is a complete run of its own (frequency band,
rate, window, step, STA, LTA, split) written to a sub-folder named after the
band; an empty table means one run with the settings above. *Add band*
copies the current settings into a new row; cells are edited in place.

### Running

- **Run**: calibrate, then extract features window by window, per band.
  Needs the catalog unless a calibration is reused.
- **Preprocess only**: filter and decimate the three components and write
  them as a raw float32 stream, for model training that wants waveforms
  rather than features.
- **Dry run**: validate the settings and list the runs that would happen,
  without touching the data.
- **Stop**: ends the job after the window in progress; nothing partial is
  written.

*Reuse a previous run's calibration* takes a `*_calibration.json` from an
earlier run (same station, same rate) instead of calibrating again. *Bands
to run* limits a banded config to the named bands.

Progress and the log are in the Jobs panel and in the **Status** tab.
Warnings about settings (a corner near Nyquist, an STA longer than the
window) appear there before the run starts; errors that would corrupt the
output (a non-positive rate, duplicate band names) stop it with a message.

### Outputs

For a waveform folder `<dir>`, in the output directory (or its band
sub-folder):

| file | content |
|---|---|
| `<dir>_features.npy`, `<dir>_features.csv` | one row per window: `Pencere_ID` (`<dir>_w01`, …), `Zaman_Dk` (end of the window, epoch minutes), the features, their `_DEV` columns (difference to the previous window), and `E_INTERP_FRAC`, `N_INTERP_FRAC`, `Z_INTERP_FRAC`, the share of the window each component had to be interpolated over a gap. Chaos-only runs write `<dir>_chaos_features.*`. |
| `<dir>_calibration.json` | the calibrated chaos parameters, their spread, and how many windows were used |
| `<dir>_run_metadata.json` | the complete settings the run used, loadable as a config |
| `<dir>_preprocessed.f32`, `.f32.json` | *Preprocess only*: E N Z interleaved little-endian float32, and a sidecar with the rate, NaN counts and the time segments |

The **Results** tab lists these files and previews them: the tables with
their columns, the calibration with a summary, the stream with its sidecar.
*Open folder* shows the directory in your file manager.

In Python:

```python
import numpy as np
f = np.load("ELZG_features.npy")          # structured array, f["Z_RMS"], f["Pencere_ID"]
w = np.memmap("ELZG_preprocessed.f32", dtype="<f4", mode="r").reshape(-1, 3)
```

Windows that cover a gap carry an `*_INTERP_FRAC` above zero; filter on it
before trusting a chaos measurement there.

## Machine learning: models and experiments

The four steps of **3. Machine learning** share one set of settings: **1 ·
Dataset and classes** (where the windows come from, the classes of days
before the event, the split by day), **2 · Models** (which models are
trained, how the features are scaled), **3 · Tuning** (how the best
parameters are chosen, the steps of a run, the parameter grids) and **4 ·
Results and comparison** (every case's scores beside the baseline, then the
experiments). Together they are the `sfc` tool: it labels the windows of a station by how many
days before an earthquake they were recorded, splits them by day, trains and
tunes several classifiers and keeps every experiment comparable. It reads
and writes `sfc`'s own files (`project.toml`, `results/.../models/<run>/`,
`experiments.csv`), so a project started with the Python tool can continue
here. The models themselves come from XGBoost, libsvm and a small neural
network built into the application; numbers differ slightly from the Python
tool's (different random streams and solvers), so keep a paper's tables with
the implementation that produced them. With a study open, the bar at the
top can take the feature table of a finished Features run of the study, and
*Save as study recipe…* turns the settings into a recipe.

### Project and data

- **Project folder**: the folder holding `project.toml`; results go under
  `results/<station>/<event>/N/` inside it. A new folder starts from the
  defaults; *Save project.toml* writes the settings.
- **Labelled windows**: either `sfc`'s `<STATION>_N_features_labeled.csv`,
  or a feature table from the Features steps. For the latter the **class
  table** labels the days: label 0 for the days 1 to 30 before the event,
  every day; label 1 for days 31 to 90, every second day; and so on, with
  the planned days moved to the nearest day that has data when one is
  missing, and the event day itself as label 0 up to the cutoff hour. The
  line under the fields reports the windows and days per label; its tooltip
  shows which days were chosen and why. The labelled table is also written
  in `sfc`'s layout beside the results when a run starts.

### Settings

The form covers what changes between experiments; the TOML beside it is the
whole `project.toml` for anything else (the parameter grids, the scatter
lists). *Apply TOML* takes the text back into the form.

- **Event and labels**: station, event name, event time (UTC; only the
  hours before it are used on the event day), the class table, merging
  labels into fewer classes (one class per label, e.g. `0,1,1,2`), and
  months per class as a seasonal control.
- **Features and split**: the feature columns (ticked from the source's
  numeric columns), the scaler fitted on the training days (robust,
  standard, minmax) with clipping, the shares of days per label that go to
  training and validation (the rest is the test set), the seed.
- **Models and tuning**: the run name, the baseline models (logistic
  regression and the SVM kernels), the tree models (random forest, gradient
  boosting, XGBoost), balanced class weights, the metric that picks the
  best parameters (macro F1 or accuracy), k-fold cross-validation over the
  train + validation days instead of the fixed validation days, whether to
  save the models, and the network's epochs, patience and oversampling.

### Run

Tick the steps (the order is fixed): data understanding, split, split
visualization, baseline, ann, trees, error timeline, compare. *Run* starts a
job; its log appears beside the steps and in the Jobs panel, with the same
lines the Python tool prints: every parameter combination with its
validation score, the best one, train/validation/test metrics and the
confusion matrix of every model. A rerun of a run name adds rows to
`experiments.csv`; the latest per model counts.

### Experiments

Every run with the number of models, its best model by validation F1, its
test metrics and the settings in which it differs from the project. Select
a run to see its trials, and every file it wrote: figures (class
distribution, box plots, histograms, correlation, split counts, feature
distributions per split, a PCA scatter, feature scatter pairs, confusion
matrices, ROC curves, the loss curve, error timelines, the model
comparison), the reports and the settings snapshot. *HTML report* writes
one self-contained page with every run's metrics, confusion matrices and
figures and opens it. *Delete run…* removes a run's folder and rows.

## Catalog, Sub-regions and Figures: earthquakes, faults, labels, figures and regions

Three steps share this part of the application. **1. Catalog → 1 · Catalog
and area** chooses the catalog (the study's, the built-in list, a file, or
one downloaded there from an FDSN event service: with a study open into the
study folder, as the study's catalog; without one into a folder you choose)
and which of its events are kept: dates, magnitude, depth, a fault zone, a
circle or an area drawn on the map; the kept events are listed with their
count, Mc estimate and date range, and go on to the Sub-regions or straight
to the Indicators. **1. Catalog → 2 · Sub-regions (SOM)** splits the kept
epicentres into seismic regions (*Regions* below); a region chosen in its
table goes on to the Indicators with its own catalog. **2. Waveforms → 5 ·
Figures** takes a feature table and puts it next to the earthquake catalog
and the faults, the way the SCAP platform did: which events happened near
the station and when, which fault is closest, a label per window, and the
figures.

### Inputs (top of the page)

- **Feature table**: a `<name>_features.npy` or `.csv` from the Features
  page. The run metadata beside it supplies the station code and the window
  length. SCAP's own result CSVs (`YYYY_MM_DD_HH_wNN` window ids) load too.
- **Earthquake catalog**: the AFAD export, CSV or `.gz`, with the time zone
  its times are in (AFAD exports are UTC; SCAP kept a copy in Turkey time).
- **Station list** and **Station**: the code is looked up in the list (the
  built-in AFAD list when the field is empty); tick *position* to type the
  latitude and longitude instead.
- **Fault lines**: the MTA active fault shapefile (`.shp` with its `.dbf`),
  optional. MTA sells this data and does not allow redistribution, so it is
  not shipped with the application; any polyline shapefile works. Without
  one, the Regions maps draw the shipped EFSM20 fault sources, which are a
  hazard model's simplified sources and not an active fault map.

With a study open, the bar above these fields can fill them from the study
and one of its cases and stations.

Everything below updates as soon as these are set.

### Catalog

The events of the table's period that matter at the station, by SCAP's
distance bands (all events within 100 km, M3+ to 300 km, M5+ to 500 km, M6+
to 1000 km), with distance, direction and, when the fault lines are loaded,
the nearest fault to each epicentre and which side of it the event lies. The
summary names the main event (the largest M5+). The map shows the station,
the events coloured by band and sized by magnitude, the main event, the
distance rings and the faults; set the half-width to zoom. *Map as PNG/SVG*
and *Events as CSV* export them.

### Labels

Adds SCAP's columns to the table: for every window the events whose origin
time falls inside it, their magnitudes, positions, distances, distance
classes (1: to 100 km, 2: to 300, 3: to 500, 4: beyond) and directions from
the station, the count, and a 0/1 flag. Writes `<name>_etiketli.csv` and
`.npy` beside the table and previews the result.

### Figures

Any numeric column as SCAP drew its metrics: a filled trace (red above zero,
blue below) with the earthquakes on a right-hand magnitude axis, one marker
shape per distance band, coloured by depth, labelled from M5. Three views:
*One day*, *All days* end to end (with the main event as a red line), or a
window of days *Around the main event*. The y range follows SCAP for its
five metrics and the data otherwise; untick *automatic range* to fix it.
Export the shown figure as PNG (at the chosen dpi) or SVG, or every daily
figure plus the combined one into a folder as a job.

### Grid

Station comparison: add the feature tables of several stations, pick the
column, and *Build grid* renders the daily figures of every station for the
days they share, stations down and days across, as one PNG.

### Regions

Seismic regionalisation: the epicentres of the catalog loaded at the top are
grouped into regions, each region is written as a catalog of its own, and
the result is drawn on a map. This pane is a port of the
`earthquake-clustering-eafz` script by Zeynep Çalım (MIT), the code of
Z. Çalım, S. Çimen, T. Yıldırım and Ş. Ersoy, "Analysis and Visualization of
Seismic Activity Before and After a Major Earthquake for Earthquake
Prediction in High-Risk Areas", 2025 33rd Signal Processing and
Communications Applications Conference (SIU), pp. 1–4,
doi:[10.1109/SIU66497.2025.11111859](https://doi.org/10.1109/SIU66497.2025.11111859).

Only the latitude and longitude columns are used (`latitude`/`enlem`,
`longitude`/`boylam`, any case), so a table without dates or magnitudes
works here even though the other panes cannot use it; rows without
coordinates are skipped.

- **Methods**:
  - *SOM*: a self-organising map of 1 × *Regions* units; every event joins
    the region of its nearest unit. A unit that attracts no event gives no
    region, so there can be fewer regions than asked for.
  - *SOM + Mean Shift*: a larger map (10 × 10 by default) first summarises
    the catalog, then Mean Shift groups the map's units by density and so
    decides the number of regions itself. *Mean Shift quantile* sets its
    bandwidth: a larger value gives fewer, larger regions.
  - *Training iterations* and *Random seed* apply to both. The same seed
    gives the same regions.
- **Maps**: *Area name* is the first line of the map titles. *Marker* adds a
  labelled point (a station, a city). The layers are the country outlines
  shipped with the application, the faults (the shapefile loaded at the top
  of the page, or, when none is loaded, the shipped fault sources, labelled
  *Seismogenic fault sources, EFSM20 (hazard model)* with their attribution
  under the map), a *Provinces* polygon shapefile if you give one, and the
  *Cities* labels: the sixteen cities around the East Anatolian Fault by
  default, or your own CSV of `lat, lon, name` (an optional `align` column
  with `right` puts the label left of the point). Maps are 12 × 10 inches at
  the chosen dpi; tick *and SVG* for a vector copy (large for big catalogs).
- **Run** starts a job. The pane then lists every region (centre, latitude
  and longitude range, number of events, file) and shows the maps; choose
  the map above the picture. The map language is the application's.

The output folder receives the script's files and two more:

| file | content |
|---|---|
| `map_01_study_area_plain.png` | every event, no layers |
| `map_02_study_area_geographic.png` | every event over the boundaries and faults |
| `map_03_som.png`, `map_04_som_meanshift.png` | the regions of each method, with their centres |
| `som_region_N.csv`, `sommeanshift_region_N.csv` | the catalog lines of region N, every original column untouched |
| `regions_summary.csv` | the region table |
| `regions_run.json` | what was run: settings, the catalog's SHA-256, the layers used, the version |

The script's interactive HTML maps are not produced; the map in the pane
replaces them. The clustering is this application's own implementation of
the same two algorithms (the script uses MiniSom and scikit-learn), with its
own random numbers: for a seed the regions are reproducible here, but they
are not the Python script's regions event for event. Keep a paper's maps and
tables with the implementation that produced them. Map lines come from
Natural Earth and do not necessarily depict accepted national boundaries;
the maps say so.

## Indicators: catalog-based seismicity indicators

The **Indicators** step (**1. Catalog → 3 · Indicators**) works on the
earthquake catalog alone, the way the
Catalog-Based-Indicators tool did: it slides a time window over the events
of a region and computes, for every window, the Gutenberg-Richter b- and
a-value, the magnitude deficit, the square-root energy release rate, η (the
scatter around the Gutenberg-Richter line), μ (the mean interval between
characteristic events), the mean magnitude and the elapsed time, then
smooths them and plots them with the M5+ events marked. It follows the
tested fork of that tool, so undefined values are blank rather than zero.
With a study open, the bar at the top can take the catalog and a case's
place from the study, and *Save as study recipe…* turns the settings into a
recipe (its window and step must be in months).

### Catalog and selection

- **Earthquake catalog**: an AFAD export (CSV or `.gz`) with `Date` in
  `dd/mm/YYYY HH:MM:SS`, `Latitude`, `Longitude` and `Magnitude`. *Describe*
  loads it, applies the selection below and reports what is left.
- **Events**: the *whole catalog*, the events within a *buffer* of the
  **East Anatolian Fault Zone** (its main strand from Karlıova to Antakya
  and the northern Sürgü-Çardak strand, from the GEM Global Active Faults
  Database, CC BY-SA 4.0, shipped beside the application as a separate data
  file under its own licence), the events near
  the traces of your own **GeoJSON** file (LineString features; a `strand`
  property lets you pick strands), or the events **within a circle**. The
  default is the EAFZ with a 30 km buffer.
- **From date** drops the events before a date, for instance before a
  network densified.
- **Homogenise magnitudes** maps the AFAD magnitudes before 2013-11-20 (Md,
  then the older Ml) onto the 2014-2019 ML/Mw practice by matching
  exceedance rates. The conversion shipped with the application was fitted
  on the declustered national catalog; *Fit…* refits it on a national AFAD
  catalog of your own and saves it as JSON. Mixing the periods without this
  puts an artificial regime change into every indicator (within 30 km of
  the EAFZ, Mc and the b-value both jump at the start of 2014).
- **Decluster** keeps only the Gardner-Knopoff mainshocks and singles. Most
  indicators then rest on far fewer events.

### Indicators

- **Completeness Mc**: events below it do not enter the b-value, a-value
  and η. *Estimate* gives the maximum-curvature estimate plus 0.2 on the
  selected events. The original analysis used 1.3 for the EAFZ; with the
  2014+ ML catalog use about 2.0.
- **Magnitude bin**: the catalog's rounding (0.1 for AFAD); the b-value
  uses Mc minus half a bin.
- **Window** and **Step** in days, weeks, months or years, as calendar
  durations (a month step from the 31st lands on the last day of the next
  month). The windows start at the first event and advance by the step while
  they fit before the last event; an event on a window's end belongs to the
  next window.
- **Half-Gauss σ**: the mean magnitude and the energy rate are also
  computed with weights rising towards the newest event.
- **Moving averages**: trailing averages over the given numbers of windows,
  one figure per average, or all of them *on one figure*.
- **Bollinger bands**: a trailing mean with bands at ± k sample standard
  deviations.
- **Risk label**: `Risk_Durumu` marks the windows that end within the given
  number of days before an event of at least the given magnitude ("3 aydan
  az", otherwise "3 aydan fazla").
- **Output root**, **Figures**: the run writes into
  `Deprem_Analiz_Grafikleri_<catalog>_<selection>_<window>_<step>_Dikdörtgen/`
  under the root, with PNG figures at the chosen dpi, or the table alone.

### Results

The run is a job (stop it from the jobs panel or the *Stop* button). Its
folder holds `<prefix>_pencereler.csv`, the window table with the columns
of the original tool (`Window_Index`, `x_label`, `Window_Start_Time`,
`Window_End_Time`, `T`, `b_value`, `a_value`, `Delta_M`, `eta`, `mu`,
`Event_Count`, `Mmax_obs`, `Mmean_rectangular`, `dE_sqrt_rectangular`,
`Mmean_half_gauss`, `dE_sqrt_half_gauss`, `Mmax_obs_first_5_to_6`,
`Mmax_obs_first_6_plus`, `Risk_Durumu`), the annual event counts and one
figure per indicator, moving average and Bollinger setting. The *Results*
pane shows the table and the figures of the last run; *Open an earlier
run…* shows any such folder.

The figures mark the window in which each M5-6 (purple star) and M6+
(orange star) event first appears. The table is readable by the Python
tools; numbers are written as pandas writes them.

## Density maps: where the earthquakes cluster, window by window

The **Density maps** step (**1. Catalog → 4 · Density maps**; *Haritalandırma*
in Turkish) draws the seismic density maps of SYAS, the mapping of SismoKaos
and of Analiz Merkezi, inside the application: no Python and nothing to
install. It slides a time window over the events kept in **Catalog and
area**, counts them per grid cell and spreads the counts linearly over a
200 × 200 grid covering the area, then shows the windows one after another on
the map.

### Events and settings

- **Events** are the catalog and the area of the *Catalog and area* step
  (rectangle, circle, fault zone or GeoJSON area, with its date, magnitude
  and depth limits). Only events inside the area count, not merely inside
  its bounding box; the map covers the bounding box. The step reads the
  selection again whenever it is shown, so change it on *Catalog and area*.
- **From** and **To**: the period, whole days, both included; by default
  the first and last day of the kept events.
- **Window length** (days, default 90) and **Shift** (days, default 7). The
  first window starts on the day of the first event; a window that would end
  after the day of the last event is not drawn; a window with no event is
  skipped and not numbered. Unlike SYAS, the last earthquake of the period is
  counted (SYAS dropped it).
- **Cell size** (degrees, default 0.1). As in SYAS, a cell holds the events
  above its southern and western edges up to and including its northern and
  eastern edges, its count is placed at its south-west corner, and the
  strip beyond the last whole cell of the area is not counted.
- **Scale**: *common to every window* (the default; the top is the fullest
  cell of any window on SYAS's fixed grid of Turkey, 36–42° N, 26–45° E, so
  windows can be compared) or *per window* (each window's own maximum).
- **Maximum density** (0 = none) caps the top of the scale, so that one
  extreme cluster does not wash out the rest.
- **Minimum magnitude** (0 = none) leaves smaller events out.

### Running and reading the map

*Run* starts a job (stop it with *Stop* or from the jobs panel). The report
counts the maps drawn, the windows skipped for too little data (fewer than
four filled cells) and, separately, the windows skipped because of an error
(for instance every filled cell on one line, which cannot be triangulated;
the reason is in the log).

The map shows the area and the current window's layer in the colours of the
main map's earthquakes, green → yellow → orange → red → dark red in 19
bands, the lowest band transparent. While the layer is on, stations are
drawn faint and the area loses its fill; *Density layer* turns it off. The
colour scale is under the map. The slider, *Previous*, *Next* and *Play*
move through the windows; the line under them gives the window's dates, its
number of events and its three fullest cells.

### Saving

- **Save maps (PNG)…**: each drawn window as `NNN.png` (1600 × 1200, with
  the title, the dates and the colour scale), numbered as the windows.
- **Save grids and summary…**: `maps_data/NNN.npy` (each window's 200 × 200
  grid, float64, row 0 = south, as SYAS saves it, readable with
  `numpy.load`), `windows.csv` (one row per window: dates, events, filled
  cells, fullest cell, status, top of the scale, error) and `hotspots.csv`
  (the three fullest cells of each window).

A folder that already holds an earlier save is never overwritten: the new
files go into a subfolder `density_<date>_<time>` of it.

### How close to SYAS

Windows, cell counts, skipped windows and the common scale are the same as
SYAS's. The interpolation triangulates the filled cells itself instead of
with Qhull: where four filled cells lie on one circle either triangulation
is correct and the two programs may choose differently, so inside such
squares the values differ. On the reference catalog of the tests this
changes about 2.6% of the coloured map (4.6% of the grid points); everywhere
else the grids agree to 1e-9.

## Early warning page: ayzek

This page runs **ayzek**, the earthquake early-warning pipeline: it reads
continuous three-component waveforms from several stations, detects an
earthquake at each station with a learned detector, declares an event when
the stations agree within the P travel time, estimates the magnitude from the
peak P displacement and locates the event. ayzek is a separate program
(GPL-3.0-or-later, by H. Oğuz Bolat, Sibel Çimen, Bülent Bolat and Tülay
Yıldırım, Yıldız Technical University; <https://doi.org/10.5281/zenodo.23672495>),
frozen at its version 1.0.0 and shipped beside the application with its
model weights, its licence and its source (`third_party/ayzek`). The page
builds its command line and shows what it prints; nothing of the method is
reimplemented here. Please cite ayzek when you use its results.

The line at the top says which copy will run: the one shipped with the
application, a path you chose (*Choose executable...*), or one found on the
PATH; *Use the shipped copy* forgets a chosen path. The shipped copy's
`models/` folder is used unless you set another one.

### Replay

- **Input: Replay miniSEED files.** Add one file per station, each holding
  that station's HH? channels at 100 Hz. The station code is read from the
  records and its position from the station table, which lists the TU and
  KO networks; for another network give your own table (`code,lat,lon`).
- **Speed**: 1 is real time, 10 ten times faster, 0 as fast as the machine
  allows. **Detect from (UTC)** suppresses triggers before a time while the
  earlier data still warms up the filters.
- **AFAD catalog**: an AFAD export (CSV). With it, every alarm is compared
  with the catalogue and the final report counts correct, false and missed
  alarms; without it, alarms are reported but not scored.

### Live

- **Input: Live SeedLink stream.** Give the server as `HOST:PORT` and the
  streams as `NET.STA[,NET.STA...]`; every station needs coordinates in the
  station table. **Archive to** appends every record received to
  `DIR/STATION.mseed`, which replays later like any file. **Duration** stops
  the input after that many seconds; 0 runs until you press *Stop*.
- Live input is not available in the Windows build of ayzek (it needs POSIX
  sockets); replay files instead.

### Detection settings

The defaults are ayzek's frozen ones; a field reading *default* leaves the
option out. **Detector** chooses the 6 s window detector (three seeds), the
streaming onset transformer, or the STA/LTA and FilterPicker references.
**Stations to declare**, **Trigger threshold**, **Trigger windows**,
**Instant threshold** and **Release** are the trigger rule; **Location**
picks the transformer's geometry head or the P and S picks. **Assess every
alarm** judges each alarm from its S-P picks and writes `assess.csv` in the
output folder; **Write every window's detector probability** fills
`scores/` there. **Warning sites** (`NAME,LAT,LON`, one per line) add the
S-wave warning time at those places to the report. **Extra options** passes
anything else as on the command line (`ayzek --help` lists them;
`third_party/ayzek/README.md` explains them).

### Results

While the run goes, every tagged line ayzek prints (`ALARM`, `PLOC`, `PDMAG`,
`LOCATE`, `ASSESS`...) is a row of the table: the alarm number, its time
and the message. The full output, including the final report, is in the
log below it, and the line under the log summarises the report's counts:
alarms, how many match a catalogue event, catalogue events detected (and
detected before the S wave) and missed. *Open output folder* opens the
working directory of the run.

## Settings page

**Interface** chooses the language and the theme.

**Study runs** has *Runs at the same time*: how many cells of the Runs tab
run at once (default 2); the others wait in the queue. A feature extraction
uses several processor cores and unpacks its waveform files, so more at
once is not always faster.

**Long jobs** has *Tell me when jobs end*, with *after at least* so many
seconds (default 60; with 0 every job is announced), and *Keep the computer
awake while jobs run*; both are described under
[The window](#the-window).

**Waveform scan** has two things. *Files read at once* is how many waveform
files the exact coverage scan of a study reads at the same time. *Automatic*
leaves two processor cores free and uses at most six; lower it if the
computer gets sluggish during a scan. On a slow external drive a higher
number rarely helps, because the drive is then the limit. Beside it is how
many waveform files have their exact coverage in the scan cache, and *Clear
scan cache*, which removes those results: the studies' own indexes and your
data are not touched, and the files are read again when a study needs them.

*Advanced: the original command-line tools*, folded away at the bottom,
locates the
original command-line tools (`sismokaos`, `sfc`, `tdvms`) for anyone who
wants to run them beside the application: give the executable or the
project directory (a checkout with its `pyproject.toml`), and *Check* asks
the tool for its version. Nothing in the other pages needs this; every tool
is built into the application. The `ayzek` entry is the exception: it is a
separate program, shown here as *shipped with the application*, and the
Early warning page runs it.

## Where files live

| what | Linux | macOS | Windows |
|---|---|---|---|
| application settings (window layout, language, last folders, last study) | `~/.config/sismokaos/sismokaos-gui.conf` | `~/Library/Preferences/com.sismokaos.sismokaos-gui.plist` | registry, `HKCU\Software\sismokaos\sismokaos-gui` |
| mailbox and defaults (`mailbox.env`, `settings.env`), and the built-in lists once updated (`stations.csv`, `events.csv`) | `~/.config/tdvms/` | `~/.config/tdvms/` | `%APPDATA%\tdvms\` |
| a study (`study.toml`, `waveforms.index.json`, downloaded catalogs, exports, every run's results, `run.json` and `run.log`) | the study folder you chose | | |
| your waveforms | wherever they are; the study only records the folders | | |
| the scan cache (exact coverage of waveform files already read; safe to delete) | `~/.cache/sismokaos/sismokaos-gui/waveform-scans/` | the user's cache folder; the Settings page shows the path when you hover the line | the user's cache folder; as on macOS |
| campaigns, ledgers, downloaded archives | the campaigns folder you chose | | |
| feature extraction results, labelled tables | the output directory you chose | | |
| classification projects (`project.toml`, `results/`) | the project folder you chose | | |
| indicator tables and figures (`Deprem_Analiz_Grafikleri_*/`) | the output root you chose (`~/indicators` by default) | | |
| region maps, per-region catalogs, `regions_run.json` | the output folder you chose (`~/regions` by default) | | |
| ayzek's assessment table and scores | the output folder you chose (your home folder when empty) | | |
| the shipped ayzek (executable, `models/`, licence) | inside the AppImage, `usr/share/sismokaos-gui/ayzek` | `sismokaos-gui.app/Contents/Resources/ayzek` | `ayzek\` beside the executable |
| the shipped fault data files (with their licences and provenance) | inside the AppImage, `usr/share/sismokaos-gui/data` | `sismokaos-gui.app/Contents/Resources/data` | `data\` beside the executable |

Campaign files are shared with the command-line `tdvms` tool, which uses the
same ledger and env files but a different lock file: never run both on the
same campaign at the same time.

## Known limits

Stated plainly, so that nobody finds them the hard way:

- **Experience on real data is one session.** One study with two earthquakes
  and eight stations has been set up on a real archive of TDVMS zips, and
  its Features runs were started, watched and stopped; what that session
  showed was put right. No study has yet been carried through to a
  comparison on real data. The two scan passes were timed on a single real
  archive (843 MB): the exact pass read about 180 MB a second per worker,
  limited by decompression and not by the SSD it was on. How fast a whole
  archive of hundreds of gigabytes goes, in particular from an external
  drive, has not been measured. Treat the first study on real data as a
  trial and check the reported coverage against what you know you have.
- **Downloads have not met the real services from the new panel.** *Download
  the missing data* and the catalog download (*Get the catalog…*) are tested
  against simulated services only: never against AFAD's portal, a real
  mailbox, or a real FDSN service. The campaign engine underneath is the
  earlier download tool. Start with one small case, and watch the first run.
- **Windows and macOS are verified by automated tests only.** Every change
  is built and tested on Linux, Windows and macOS by the project's automated
  builds, including reading archives under folders with Turkish letters in
  their names. Nobody has yet used this version by hand on Windows or macOS:
  the look of the pages, desktop notifications, keeping the computer awake,
  the updater's replacement of an installation, and the dialog that picks
  several folders at once (Qt's own, not the system's) are untried there.
- **Estimated coverage.** Before the exact scan has read a file, what it
  covers is taken from its name. A foreign file whose name is wrong about
  its period by more than a day can be left out of a Features run until the
  scan has read it.
- **What does not stop at once.** A stop is taken up between the steps of a
  run. Unpacking stops inside an archive and model training between rounds,
  but one fit of a support vector machine cannot be interrupted and is
  waited for. On quitting, a *Stopping…* window names the jobs that are
  still winding down; after ten seconds it offers *Quit now*, which ends
  the application without waiting for them.
- **A replaced waveform file of the same name and size** is not noticed by
  the Runs tab until *Scan again*, or a run, has read it; file dates are
  deliberately not used to tell files apart.
- **The bar of a Features run** divides its phases by fixed shares, a guess
  from one real session; the time left is that of the current phase only.
- **Downloads from an FDSN service** all use the one service and channel
  pattern of the FDSN form; sizes shown before a download are rough.
- **Turkish wording.** The Turkish texts are complete but under review, and
  terms may still change; `translations/GLOSSARY.md` lists them.
- **Messages from the tools themselves** (the ported libraries) are English
  where they reach a log.
- **Early warning** does not follow the open study; it keeps its own inputs.
- **Fault lines** are hazard-model fault sources, not an active fault map
  (see [Maps and fault lines](#maps-and-fault-lines)).
- **The built-in earthquake list** is for picking earthquakes only, and a
  dense catalog is not shipped (see
  [The earthquake catalog](#the-earthquake-catalog)).
- **Numbers against the Python tools.** Clustering, model training and the
  chaos features use the application's own implementations, and a study's
  Features runs read only the span. Before comparing numbers with the
  original Python tools, see
  [What the numbers mean](#what-the-numbers-mean-and-what-changed) and the
  notes in the Classification and Regions sections.

## Troubleshooting

- **A cell on the Runs tab waits.** Select it: the line under the matrix
  says what is missing and the button beside it goes there. The usual causes
  are a study with only the built-in earthquake list (Indicators and
  Features need a full catalog), a case with no ticked station, and a
  station with no waveforms for the span.
- **Every finished run turned stale.** Something they all depend on changed:
  the catalog file was replaced, its time offset was changed, or the runs
  were made with an earlier version of the application, which is the case
  once after updating to 0.4 (see
  [What the numbers mean](#what-the-numbers-mean-and-what-changed)). The
  reason is on each cell.
- **Nothing can be changed, or a run cannot be started, "its folder is not
  held by this window".** The study is open in another window, or its folder
  cannot be written (read-only media, a full or unplugged drive). Close the
  other window, or open the study from a place you can write to.
- **"The study file was changed on disk".** Something else wrote
  `study.toml`. Press *Reload* (or *File → Reload the study from disk*) and
  make the change again.
- **A run was not started for lack of disk space.** The line names what it
  needs and what is free. *Study on disk… → Clean up leftovers…* frees what
  no result needs; or lower *Runs at the same time*.
- **A waveform folder shows "Not available now".** Its drive is not
  connected, or the folder is empty. Connect the drive and *Scan again*;
  what the study knew about it is kept meanwhile.
- **A download waits for the mailbox.** Stations of AFAD's portal need the
  mailbox set up once: *Set up the mailbox…* on the panel.
- **A download ended with failed requests.** The table gives the reason per
  station; *Retry failed* asks again. *Resume the download* goes on with one
  that was interrupted.
- **Archives under a folder with Turkish letters in its name cannot be read
  (Windows).** This was a fault of versions before 0.4; update.
- **A station shows "not found" although the data is there.** Open
  *Waveforms…* and check that the folder is listed and scanned, that the
  station appears in the table (the name in the file headers counts, not the
  folder's), and whether its files are under *Skipped files…*. Only miniSEED
  2 is read.
- **The data is on another drive now.** Open the study and answer the
  *Locate…* question, or use *Moved…* in the Waveforms dialog.
- **A station has no coordinates.** In the Waveforms dialog select its row
  and *Type coordinates…* or *Load StationXML…*.
- **A map shows no fault lines, or a run stops saying a data file was not
  found.** The fault data files are missing from the installation; the
  message lists the places searched. Install again, or set `SKG_DATA_DIR` to
  a folder holding `eafz.geojson` and `faults_tr.geojson`.
- **A run says the ledger is held by another process.** Another copy of the
  application or the command-line tool has it. Stop that one; if it crashed,
  the lock clears itself after a while or can be removed (`.qlock` beside the
  ledger).
- **No mail arrives.** *Mailbox… → Check login* must succeed; for Gmail use
  an app password and make sure IMAP is enabled. Requests go out from the
  plus-addresses of the *Address* field, so that mailbox must accept them.
- **Calibration fails with too few quiet windows.** The message says which
  of three things it was. *Too little waveform data* (with the hours read
  per component): the station has too little data in the period; get more
  of it, or untick the station. *Windows hold gaps*: the data is too broken
  up. *Windows fall near a catalog earthquake*: raise the minimum magnitude
  or lower the maximum distance so fewer events exclude time, or reuse a
  calibration from a longer run of the same station.
- **Place names show "?" for Turkish letters.** In a catalog downloaded or
  a case made with an earlier version: open the study again, and download
  the catalog again. A name that still has one fits no place, or more than
  one, in the list the application carries.
- **The station is not in the embedded list.** Type its latitude and
  longitude (*set the station position directly*) or point to your own
  station list CSV with code, latitude and longitude columns.
- **Mixed sample rates in the waveform folder.** One run handles one native
  rate; split the files by rate.
- **The update check cannot reach GitHub.** It needs outgoing HTTPS; behind a
  proxy or offline, update with the install command when you can.
- **Something else.** *Help → Report a problem…* opens the report form and
  copies the diagnostics (version, system, the size of the open study; no
  personal paths and no addresses) to paste into it. Add the job's log
  (*Copy log* in the Jobs panel, or *Copy* in a run's log window). Before
  attaching a log or a screenshot, check that it shows no mailbox address or
  personal folder: the Data step masks addresses, but check all the same.

## Licence

Copyright (C) 2026 H. Oğuz Bolat.

sismokaos-gui is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option)
any later version (GPL-3.0-or-later). It is distributed in the hope that it
will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty
of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. The full text is in
`LICENSE`. Releases up to and including v0.2.1 were published under the MIT
licence and remain available under it.

The source of every release is this repository at the release's tag, with
its submodules (`git clone --recursive`).

Third-party parts, each with a provenance note:

| Part | Licence | Note |
| --- | --- | --- |
| Qt 6 (linked dynamically) | LGPL v3 | <https://www.qt.io/licensing> |
| XGBoost and dmlc-core (linked statically) | Apache 2.0 | `third_party/XGBOOST-PROVENANCE.md` |
| libsvm | BSD 3-clause | `third_party/libsvm/PROVENANCE.md` |
| toml++ | MIT | `third_party/tomlplusplus/PROVENANCE.md` |
| miniz | MIT | `third_party/miniz/PROVENANCE.md` |
| Seismogenic fault sources of Turkey and its neighbours (EFSM20, clipped and simplified; a separate data file) | CC BY 4.0 | `data/faults/PROVENANCE.md` |
| East Anatolian Fault Zone strands (GEM GAF-DB; a separate data file, distributed alongside, not as part of, the program; remains CC BY-SA 4.0) | CC BY-SA 4.0 | `data/faults/PROVENANCE.md` |
| Country outlines (Natural Earth 5.1.1, clipped and simplified) | public domain | `src/analysis/data/PROVENANCE.md` |
| Built-in earthquake list (M 5+ since 1990 around Türkiye, from the USGS FDSN event service) | public domain | `src/tdvms/data/PROVENANCE.md` |
| Place names with letters outside ASCII, 24–48° E, 32–44° N (GeoNames `cities500`, reduced; used to restore the letters USGS replaces by "?") | CC BY 4.0 | `src/text/data/PROVENANCE.md` |
| Built-in station list (the stations the AFAD TDVMS portal lists: code, network, position, instruments) | no licence stated by the source | `src/tdvms/data/PROVENANCE.md` |
| ayzek (a separate program run by the Early warning page) | GPL-3.0-or-later | `third_party/AYZEK-PROVENANCE.md` |

ayzek is not linked into the application: it is shipped beside it with its
licence, and its source is the `third_party/ayzek` submodule.

The two fault files are data, not part of the program. They are installed
as files beside it (the `data` folder of each package, with `LICENSE.txt`
and `PROVENANCE.md`) and keep their own licences:

- **Fault lines on the maps**: the crustal fault sources of the European
  Fault-Source Model 2020. Basili R., Danciu L., Beauval C., et al. (2022),
  *European Fault-Source Model 2020 (EFSM20): online data on fault geometry
  and activity parameters*, Istituto Nazionale di Geofisica e Vulcanologia
  (INGV), <https://doi.org/10.13127/efsm20>, CC BY 4.0; clipped to Turkey
  and its neighbours, simplified and reduced in attributes. These are
  simplified fault sources of a hazard model, not an active fault map.
- **The EAFZ catalog zone**: fault sections of the GEM Global Active Faults
  Database (Styron and Pagani 2020,
  <https://github.com/GEMScienceTools/gem-global-active-faults>), CC BY-SA
  4.0. A modified copy of this file that you pass on stays under CC BY-SA
  4.0.

Catalogs you load or download yourself are not part of the application and
are not redistributed by it. AFAD asks that the Disaster and Emergency
Management Presidency (AFAD), Earthquake Department, be cited as the source
when its data is used. The MTA active fault map is not shipped.
