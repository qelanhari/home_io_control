# HANDOFF: Atlantic Zone Control (temporary folder)

> **DELETE THE WHOLE `handoff/` FOLDER.** It only passes the work to another machine. Copy what you need out of the
> repository, then run `git rm -r handoff`, commit and push. It must never be part of a pull request to
> `laberning/home_io_control`. It is alone in the last commit of this branch, so dropping that commit works too.

Written 2026-12-30. Topic: [issue #339](https://github.com/laberning/home_io_control/issues/339). Read the issue and
the maintainer's reply of 2026-12-30 first; this file does not repeat the entry tables given there.

## Where things stand

- The maintainer accepted the Zone Control, reads first, and built the general part himself. It is on upstream `main`
  (looked at `9c83206`): `zones:` lists, table reads, commands that wait for a busy unit, optimistic cards, and
  `0x46`/`0x48`/`0x4A` counted as known commands.
- **No pull request is open and nobody has answered his reply yet.**
- This branch, `feat/zone-control-native`, was written before that, on `0f436f1` (15 commits behind `9c83206`). It is a
  separate component, `home_io_zone_control`, on `TransferSession` / `TransferWriteSession`. It passes its host tests
  and matched the version in use in 36 of 36 simulated scenarios. **It has never run on a board.**
- `zone-control` on the same fork is the older version, with its own session code. It is the one that runs at home.

**Do not rebase this branch into a PR.** Merging upstream `main` conflicts in `device_transfer_tables.h`,
`proto_constants.h`, `radio_soft_phy.cpp` and `transfer_session.h`, and much of the component is now covered by
upstream's shared code. Start new branches from upstream `main` and take facts and tests from here:

| Take | From |
|---|---|
| Offsets, ranges, table size, write entries | `components/home_io_control/device_transfer_tables.h` |
| The unit's gaps (`TRANSFER_ZONE_CONTROL_*`) | `components/home_io_control/proto_timing.h` |
| Behaviour seen on the unit, as test cases | `tests/zone_control/` |
| Leave out | `3c2fe6d`: `zone_read`, a home tool that goes past the read allowlist |

## What the maintainer decided

- One recipe row for the unit, up to 33 bytes, one table read for all rooms. Keep the single entries listed too, for
  the read-back after a write.
- One `sensor:` entry for the unit with a `zones:` list; each zone has `zone:`, its `climate:` card and its sensors.
  The mode of the unit is a select on the entry itself.
- Commands wait for 1.5 s of quiet and are retried on status 6 for about 10 s. Scheduled reads keep 15 s for now.
- Drying and the weekly programs come later. Ask in the issue before building around something unclear.

## Next steps

Guide: `docs/contributing.md` on upstream `main`, "Adding a unit with zones".

**PR 1, read side**
1. In `device_types.cpp`, the `ZONE_CONTROL` row (`CAP_NONE`, flags 0) cannot be chosen in YAML yet: make its name
   selectable and set `max_zone`. Put the same number in `ZONE_LIMITS` of `device_tables.py`. Five rooms answered
   here, so the guide's rule ("the highest zone that hardware has answered for") gives 5. This branch uses 8: do not
   copy that.
2. Recipe row with its offsets, `max_bytes` 33, `open_gap_ms` and `block_gap_ms`. In a temperature table, room 1 starts
   at byte 1 (after the marker) and rooms are 2 bytes apart. The other tables are in `tables/` as raw bytes.
3. Readings with `scope = ZONE`, `zone_distance` and `table`, and their mirror in `device_tables.py`.
4. Corpus captures, supported-devices row, device page, tests. Several existing tests expect the Zone Control to be
   unsupported (`device_readings_test`, `device_types_table_test`, `device_type_sync_test`).

**PR 2, write side, then the cards**
1. Write entries with `read_back_tries`: after a write the entry read `41 FF FF`, then `40`, then the value, 2.3 s
   after the write. Upstream allows at most four tries.
2. Heating targets 16.0 to 30.0, cooling targets 18.0 to 30.0.
3. Leaving stop switches every room on about 15 s later, by the unit itself: the cards must follow it. A room only
   takes a command for the side (heating or cooling) that is active.

## What he asked for, and what we have

| Asked | State |
|---|---|
| Complete frames of one table read | Have one, below, made by the TaHoma. One made by the hub is still to record |
| Complete frames of one single read | The captures hold some made by thermostats, for example of `0x0027`. None made by the hub |
| Complete frames of one write with all its read-backs | **To record from the hub.** Its own frames are not in our logs, only the results. The captures do hold writes made by thermostats |
| The same on the cooling side | **To record from the hub.** `mode_clim.log` and `telecommande3.log` hold thermostat writes of the unit's mode and of `0x01CD` (cooling switch of room 1) |
| After a write, does a whole-table read also answer without a value at first? | **Unknown, to measure** |
| Share of time within 15 s of a foreign frame, idle, with the three commands accepted | The issue says 2 to 7 %, 40 % with the TaHoma app open, over 85 % with a thermostat in use. Not established whether the idle figure already counted the three commands: measure again |
| Is 18.0 the lowest cooling target? | Yes: the unit declares 18.0 at `0x0261` + room. `ace7b90` fixes it here; `zone-control` still accepts 16.0 |

The room temperatures of all rooms (`0x0189`), complete, without CRC as our capture prints it. The board (SX1262) was
only listening. `4329BE` is the unit. First column: the board's clock in ms.

```
458827 868250000  51 00 43 29 BE AA AA AA 46 08 0C 00 10 01 01 89 00 00
458838 868250000  8C 00 AA AA AA 43 29 BE 47 00 00 00 00
459199 869850000  51 00 43 29 BE AA AA AA 46 08 0C 00 10 02 01 89 00 00
459212 869850000  8C 00 AA AA AA 43 29 BE 47 56 01 00 21
459249 868250000  4B 00 43 29 BE AA AA AA 4A 56 00 02
459267 868250000  9D 00 AA AA AA 43 29 BE 4B 56 00 02 80 00 DD 00 CE 00 D2 00 E8 00 D3 00 00 00 00 00 00 FF
459291 868950000  4B 00 43 29 BE AA AA AA 4A 56 00 01
459309 868950000  9A 00 AA AA AA 43 29 BE 4B 56 00 01 FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF
459350 869850000  4B 00 43 29 BE AA AA AA 4A 56 00 00
459393 869850000  8B 00 AA AA AA 43 29 BE 4B 56 00 00
```

Rooms 1 to 5: 22.1, 20.6, 21.0, 23.2, 21.1. Blocks are numbered down: 2, 1, then 0 to close.

## Files in this folder

| Path | What it is |
|---|---|
| `captures/*.log` | Our radio logs, reduced to the Zone Control. `io_capture` lines are complete frames of others; `Try`, `DATA` and `RESULT` lines are the hub's own reads and writes, without their frames |
| `captures/mode_clim.log`, `telecommande3.log` | A room thermostat in use: mode of the unit and room switches |
| `captures/essai_local.log` | The first writes from the hub: target and switch of room 4, with busy answers and retries |
| `tables/bureau_*.json` | 150 or so entries read by the hub around that test: before, with the new target, with the room on, put back; beside them the states the TaHoma's API gave at the time |
| `parity/` | The 36 scenarios against a simulated unit; see its README. Build the image first with `docker build -t hioc-test handoff/parity`, then use this repository as the tree |
| `tools/` | `io_zone.py` reads, dumps and compares entries, `io_capture.py` listens, `io_frames.py` decodes. Written for the owner's private repository: their paths and `BOARD_IP` need adjusting |
| `io_zone/` | The discovery component that `io_zone.py write` needs. Its write only accepts entries declared in YAML |

**Changed before publishing:** the TaHoma's node id is `AAAAAA` everywhere, in names and in frame bytes, so a CRC check
on those frames fails. Times start at 0 in most files. Frames of other devices and room names are left out,
and the weekly programs and absence entries are missing from `tables/`. Say so if a frame goes into the corpus.

## Rules

- **Ask the owner before anything goes to the maintainer**: a comment, an issue or a pull request. Pushing to the fork
  was agreed for this handoff only.
- Say in every PR that the work is AI-assisted; the maintainer asks for it (#209).
- The unit is in use in a lived-in house. Ask before flashing the board or writing to the unit; write tests go to
  **room 4 only**, and put its values back. Reads are harmless.
- Never publish the system key or a pairing or key-extraction log.
- Heavy builds: one at a time, two cores at most if the machine also does other work.

## Setup on the new machine

```bash
git clone git@github.com:qelanhari/home_io_control.git && cd home_io_control
git remote add upstream https://github.com/laberning/home_io_control
git fetch --all
git switch feat/zone-control-native
cp -R handoff ~/zone-control-handoff                            # then delete it here, see the top
git switch -c feat/zone-control-read --no-track upstream/main   # the first PR
```

Toolchain and test targets: `docs/development-setup.md`.

Not here: the unfiltered logs, the board's YAML and its secrets. They stay on the first Mac. Recording the missing
frames needs the board, so the owner's home network. The first PR can be written and host-tested without it.
