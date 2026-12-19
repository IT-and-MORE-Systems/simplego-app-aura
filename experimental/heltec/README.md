# Experimental Heltec V1 receiver

This standalone classic ESP32 laboratory project is outside the Phone P4/C6 build.
The normal receiver stays locked. No physical reception or RF silence has been established.
Do not deploy the experiment or reuse an earlier authorization.

## Unresolved Channel 13 startup

One signed laboratory attempt reached READY13. The host issued AURA13! but received no
valid BEGIN13. No magnitude frames were validated. No waterfall or radio activity was
demonstrated. The complete original flash was restored and compared byte for byte.
The previous reader discarded unexpected startup bytes. Command delivery, a driver failure,
timeout and reset remain distinguishable only in a new trace.

## Next diagnostic step

1. Use ESP-IDF 6.1.1 and Python with esptool 5.7.0, pyserial, cryptography, pyelftools and Tk.
   Adapt the local tool paths in build-once.ps1. Run python -B test_begin13.py offline.
2. On the isolated Windows lab host, create lab13/instrumented, then run python -B lab13/diag_key.py
   once for a fresh local credential and run ./build-once.ps1 -Diagnostic in PowerShell.
   The generator instruments the shared receiver sources. No generated sources, keys,
   device pins, bootloader images, stock.bin or backup files are distributed.
3. Before any device access, obtain renewed approval. Independently validate the board,
   original bootloader and stock partition table, rebuild and verify the image, and supply
   reviewed pins and image length locally. The distributed session13.py deliberately
   refuses unreviewed hashes. Keep local credentials and configuration outside commits.
4. Perform one authorized diagnostic session with a fresh encrypted double-read backup
   and automatic full restoration. Inspect the .startup trace for the eight-byte command
   acknowledgment, paired function entries and returns, stack headroom, heap admission
   and reset reason. Identify the first failed call or unmatched entry. A missing return
   alone does not establish a crash. Do not retry automatically.

The RAM benchmark programs use synthetic input only. Historical verification scripts can
require original local build artifacts and evidence. No results or flash images are included.
