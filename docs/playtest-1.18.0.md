# Mixed Atmospheres 1.18.0

Load an existing ONI save and choose **Enable** to start mixing the gases
and liquids in the world and in pipes. Mixing starts when play resumes.
The colony gets no extra oxylite. Check breathing conditions and liquid
locks while the fluids settle.

**Back up the original and save under a new name.** Saves and autosaves
made after activation require the mod. **Keep ONI physics** keeps the
native simulation for this session. The next load of an unconverted save
offers the choice again. Existing mixture saves still go through the
[usual compatibility checks](colony-owner.md#saves).

## Verification

The release folder came from `e2cb679`. The 12 dependency checks covered
all six supported ONI builds on Linux and Windows. The native libraries
match 1.17.0 byte for byte. The solver arithmetic and checkpoint formats
are unchanged.

On ONI 766861, the input was a save made with ONI's fluid simulation,
all five gameplay packs and Expanded Outer Worlds. It had nine worlds on
a 1,462 × 320 grid, two pumps and a vent. The
[import test](colony-owner.md#verification) used the in-game dialog.

- Linux imported 3.7 kg in seven pipe cells. Another 0.4 kg came from the
  pump's original storage. The pipe accounts balanced and ONI saved at
  frame 42. The original file's SHA-256 was unchanged.
- The Windows player under Proton restored that save twice, once on a
  fresh launch and once after returning to the menu. Both restores matched
  the saved simulation. The pipe section matched the Linux writer's hash.
  The colony advanced and saved at frame 84. The [known Wine shutdown
  issue](performance-acceptance.md#patch-regression) occurred after Unity
  completed shutdown. This run tested the Windows player on Linux.
- Moono 2026.12.10.01 on Linux ran the same input with **Keep ONI physics**.
  The game advanced and wrote an ordinary ONI save. Inspection of the
  decompressed simulation data confirmed that the file contained no mixture
  envelope, owner or mixed pipe section.
- Linux restored a 1.17.0 colony with all five packs from frame 403 twice,
  without offering to import. Both images matched. It advanced and saved
  at frame 445. The input files in all four runs kept their original hashes.

The full local build passed all 96 native tests, the managed checks
(including 256 snapshot and persistence scenarios and 659 distribution
checks), and 689 Python tests. Four Windows-only PowerShell tests were
skipped on Linux. These runs cover the save transition and current game
build. They do not repeat the full historical build reload matrix or
certify every gameplay pack combination in the
[coverage inventory](ownership-coverage.md).

## Workshop verification

Steam published [Realistic Gas Physics](https://steamcommunity.com/sharedfiles/filedetails/?id=3842047795)
at 21:50:22 UTC on 2026-12-30. The uploader and an independent public
download both matched the tested folder file for file. The 48,641,170-byte
Workshop ZIP has SHA-256
`4fe92f4c8a79e96f73b8f79223873900e92e364bbceb69bc335b0941e9042c38`.

The manual ZIP, folder, change note and checksum are on the share under
`releases/1.18.0/`. The manual ZIP has SHA-256
`15c43814cf4f0e9957b4868d045e5b13106022c37690fb1490fd2c6ee257547a`.

Private evidence is in `artifacts/v1.18.0/e2cb679/` and
`artifacts/workshop/20261230T214951Z-1.18.0/`. The unconverted test save
was generated in `artifacts/vanilla-import/vanilla-vent/`.
