# dsitest

`dsitest [seconds]` (600 by default): draws a grid with a white frame on `/dev/dmdsi0` and moves a square over it while it copies
memory and loads and unloads a module. Every 10 s it prints how many of its polls found an underrun of the DSI bridge. Watch the
picture: it must stay still.

`dsitest touch [seconds]`: a dot under every finger, read from `/dev/dmgt9110` (dmgt911).
\n`dsitest shot [step]`: the frame buffer, every step-th pixel (2 by default), as base64 on the console.\n