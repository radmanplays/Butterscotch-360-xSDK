Butterscotch for Xbox 360 - test package
========================================

Contents
--------
  butterscotch.xex   the title (XEX2). Built from this repository's xbox360 branch.
  run.sh             launcher: Xenia (Windows) or a console over FTP.
  README.txt         this file.

Not included
------------
  data.win           the game's own data file. It is copyrighted and is not redistributed here.
                     Put the data.win you are entitled to use in this folder, beside the .xex.
                     Undertale 1.08 (GameMaker 1.4.1804) is the target; other GameMaker 1.4 WAD16
                     titles may work.
  data.x360shaders  optional. GML shaders are compiled offline (tools/xbox360/gm_shaders.py)
                     into this sidecar. Without it the title runs, but any draw that sets a
                     shader is dropped rather than silently drawn with the default shader.

How to run
----------
Xenia (Windows only, start-up smoke check)
    run.sh xenia
  Xenia has no display controller, so the title stops at xsdk_present_open with 0xC00000BB. This
  only proves the .xex loads and reaches display init; it does not reach gameplay.

Console (RGH/JTAG with an FTP dashboard)
    CONSOLE=192.168.0.50 FTP_USER=user FTP_PASS=pass run.sh console
  Then launch Hdd1/xsdk/butterscotch/butterscotch.xex from the dashboard. The title writes
  butterscotch.log beside the .xex.

Reading the log
---------------
  Console: butterscotch.log beside the .xex.
  Xenia:   cache\butterscotch.log under Xenia's folder, and DbgPrint output in xenia.log.

What to expect
--------------
  See docs/TESTING.md in the repository for the ordered smoke-test checklist, the expected log
  lines and what to record if something fails. Audio is a native mixer (Ogg Vorbis and PCM WAV);
  text/fonts, surfaces, textured primitives, vertex buffers and fog are implemented. GML shaders
  run when data.x360shaders is present (see above); a shader that is missing or could not be
  compiled is reported in the log and its draws are dropped, never replaced with the default
  shader.
