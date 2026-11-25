# tdvms catalogs

Copied from tdvms-pull (`src/tdvms/data/`, github.com/hogib/tdvms-pull) on
2026-11-09, unchanged, and embedded as Qt resources at `:/tdvms/data/`.

| file | contents | source |
|---|---|---|
| `stations.csv` | every station the TDVMS portal lists: code, network, latitude, longitude, instruments (of H, L, N) | the TDVMS portal, `GetStations` over TU, KO, TB, TK |
| `events.csv` | M5+ earthquakes since 1990 over the station box (34.5–43 N, 25–45.5 E) | USGS FDSN event service, public domain |
| `station_dates.csv` | when each of those stations was operating: network, code, opened, closed (empty: still operating), sensor type; a station AFAD lists twice has two rows | AFAD's station page, https://deprem.afad.gov.tr/stations, the services behind it (`Station/GetStations`, `Station/GetStationDetailFromId`); fetched once with `packaging/afad/fetch_station_dates.py`, record in `station_dates.csv.provenance.json` |

Refresh with the Catalog refresh action of the tdvms module (or
`python -m tdvms.catalog` in tdvms-pull); a refresh is a reviewable diff.

`station_dates.csv` is refreshed apart from the other two, with the *Station
dates…* action of the Data page (or the script above): it takes one request
per station. The services it reads are those of AFAD's web page, not a
published interface; they may change. Stations of `stations.csv` that the
page does not list have no row and count as "dates unknown". The dates say
when a station existed, not that it has data.
