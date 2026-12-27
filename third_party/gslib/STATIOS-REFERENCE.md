# Statios reference sources: `sgsim/sgsim2.f`, `sgsim/sgsim2.inc`

## Origin

Both files are part of the gslib-reborn snapshot
(<https://github.com/Nagyhoho1234/gslib-reborn>, commit
`7a2f144aeffe991403786b08754fe0e67e0770c1`, paths `sgsim/sgsim2.f` and
`sgsim/sgsim2.inc`). They are a 2003 Statios Software and Services
revision of the GSLIB SGSIM program. They were copied byte for byte and
are listed in `PROVENANCE.json` with status `reference-only`.

`sgsim2.f` starts with this notice, followed by the 1996 Stanford GSLIB
notice:

```text
C%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
C                                                                      %
C Copyright (C) 2003, Statios Software and Services Incorporated.  All %
C rights reserved.                                                     %
C                                                                      %
C This program has been modified from the one distributed in 1996 (see %
C below).  This version is also distributed in the hope that it will   %
C be useful, but WITHOUT ANY WARRANTY. Compiled programs based on this %
C code may be redistributed without restriction; however, this code is %
C for one developer only. Each developer or user of this source code   %
C must purchase a separate copy from Statios.                          %
C                                                                      %
C%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
```

The source is licensed "for one developer only".

## How the Workbench handles them

- **Kept as reference, by the owner's decision.** Decision U1
  (`docs/decisions.md`, round 1) keeps the Statios files in the snapshot
  with this reference file and without a history rewrite.
- **Not built.** `third_party/gslib/CMakeLists.txt` never compiles them.
  The `sgsim` executable is built from `sgsim/sgsim.f` and
  `sgsim/sgsim.inc`, which carry the 1996 Stanford notice, exactly as in
  gslib-reborn's `build_all.bat` and `build_all.sh`.
- **Excluded from every installer and source package.** Packaging must
  leave out `third_party/gslib/sgsim/sgsim2.f` and
  `third_party/gslib/sgsim/sgsim2.inc` (`PROVENANCE.json` status
  `reference-only`). The repository is private (round 3, "Visibility").
- **Credit.** The Workbench credits Statios Software and Services as the
  author of this SGSIM revision.
