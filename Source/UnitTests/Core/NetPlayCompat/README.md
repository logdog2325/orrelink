# Netplay reference files

`NetPlayCompatTest.cpp` builds each of these from fixed inputs and compares every byte. A port runs
the same test against the same files. All data is made up: no ROM, BIOS, disc or save dump content.

| File | What it is | Input |
|---|---|---|
| `connect.bin` | connect message | `ReferenceConnect()` |
| `startgame.bin` | StartGame message, with its message id | `ReferenceSettings()` |
| `team.txt` | Showdown team | this is the input |
| `team_payload.txt` | TeamData text for that team | `team.txt`, name, model, raise flag |
| `template.bin` | made-up empty Emerald save | `ReferenceTemplate()` |
| `party_save.bin` | `template.bin` with the team written in | `team.txt` |
| `bundle.bin` | party bundle taken from `party_save.bin` | |
| `bundle_payload.txt` | TeamData text for that bundle | |
| `bundle_save.bin` | save the host builds from the bundle | `template.bin`, `bundle.bin` |
| `hashes.txt` | XD state, pad input and patch hashes | `ReferenceMem1()` and the test's inputs |

If a file has to change, raise `NetPlay::COMPAT_ID` (`Source/Core/Core/NetPlayProto.h`), then run the
test once with `ORRELINK_COMPAT_WRITE=1`. `ORRELINK_COMPAT_DIR` points the test at another copy of
this folder; `gen3data.json` is read from there first, then from `Data/Sys/XDNetplay`.
