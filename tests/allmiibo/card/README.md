# Card saves and retries

This topic applies to `cylin577/pixl.js` at `c49e438cfa739197cf389d3e5bdd8f7a96227ff4`. Its Chameleon gitlink is `ffb0ccbce9b956ee7ee0afc8329bd588ff37b85c`.

## Build and run

Merge or cherry-pick the topic commit into this fork, initialize the original submodules, then build the firmware normally. The existing Make target prepares a patched copy of the card persistence translation unit in `fw/_build`. The checked-out Chameleon sources stay clean. Preparation also accepts an upstream unit that already contains the patch. A conflicting upstream edit fails the preparation step.

The tests require Python 3, Git and a native GCC-compatible C compiler. Use `CC` to select the compiler. From the project root run

```sh
git submodule update --init -- fw/components/chameleon-ultra
python3 tests/allmiibo/card/run.py
```

For a before/after comparison, pass an independent checkout of the original fork with its pinned Chameleon submodule initialized.

```sh
python3 tests/allmiibo/card/run.py --upstream --source /path/to/unmodified-fork
```

## Verified behavior

The harness runs the production save transaction, MF1 callback, slot-switch and initialization routines, write-mode menu handler and VFS/FDS write functions. It supplies simulated read/write state at their I/O boundary.

| Regression | Original fork | Topic |
| --- | --- | --- |
| Changed save and unchanged second save | Pass | Pass |
| Normal write failure and retry | Fail | Pass |
| Changing the write mode on the active slot | Fail | Pass |
| LittleFS write length and close result through FDS | Fail | Pass |
| SPIFFS write length and close result through FDS | Fail | Pass |
| Short write, RAM reverted to its original bytes, full retry | Fail | Pass |
| Failed slot switch retains the Shadow request and restarts sensing | Fail | Pass |
| Reopening with a failed save retains the active buffer for retry | Fail | Pass |
| Two failed Shadow writes followed by one successful retry | Fail | Pass |

A completed write acknowledges the CRC and Shadow transition. An incomplete write forces the next save even when RAM has returned to its former CRC. The normal fork uses LittleFS as the default store. Its write helper already propagates close errors. The FDS adapter now requires the full byte count, and the SPIFFS compatibility writer also propagates close errors. Pending retries live in RAM. Power-loss behavior and operation on a physical card or device are outside this host test.
