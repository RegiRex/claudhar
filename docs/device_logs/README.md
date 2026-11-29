# Device log tables

Tables made from the owner's device logs with the scripts in `tools/claudhar/logs/`
(`ledger3.py`, `games.py`, `fit.py`). One file per log, named
`<date>_<version>_<game>_<driver>.md` (or `.csv`), with the session's settings at the top.
`results.csv` has one row per build, game and scene; `results.py` prints a log's rows for
it, with the scene left to fill in. The raw logs of 0.0.9-alpha are kept in `raw/`,
compressed; those of older builds were not kept. A device log is
`log/claudhar_<application ID>_<date>_<time>.txt` in the app's data folder from
0.0.10-alpha on, and `log/azahar_log.txt` before.
