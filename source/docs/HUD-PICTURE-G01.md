# A picture of our own on the G01 HUD and cluster

Car: 2018 G01 X3 M40i, NBT Evo head unit on NBTevo_Y24073J, 6WB digital cluster, factory HUD.
Builds on [HUD-G01.md](HUD-G01.md) and [RIC-G01.md](RIC-G01.md).

Everything here was done parked, with no route guidance. The driving lock on plugin screens is out
of scope and is not discussed here.

## Short answer

BMW's junction view is the one place where the cluster shows a picture drawn by the head unit.
It works in two halves, and both can be driven from our own code:

1. **The window.** Guidance records on the cluster link (SOME/IP service 0xB006, see RIC-G01.md)
   tell the cluster to open a picture window on the HUD and in the cluster: a
   picture-in-picture resource of 800 x 480, a junction sketch that refers to it, and a picture
   position that is re-sent with the resource about every 0.3 s.
2. **The pixels.** They do not travel over Ethernet. The head unit has a second display output of
   800 x 480, and the cluster shows what is on it inside that window. Whatever window the head
   unit's layer manager puts on that display is what appears.

On 6 December 2026 BMW's own display test picture was shown inside the HUD window this way, and
`hud-pic` now does the same with a window of its own.

## What was found on the head unit

- Graphics are QNX Screen. `/dev/screen/` describes every display and window as text, and holds
  live snapshots of their buffers. Display 1 is the central screen; display 2 is 800 x 480.
- Windows are placed by `LayerManagerService`, a GENIVI layer manager. It reads a window's id
  string (a decimal number) when the window is created and looks it up in a built-in list that
  says which display the window belongs on. An id that is not on the list stays on the central
  screen. Id 1025 is on the list for display 2 and no factory program uses it.
- A window is only drawn when its surface is on a visible layer that is in the render order of
  layer-manager screen 1 (which is display 2), and the surface has a source region.
- The factory navigation keeps its junction-view window (id 1056) on display 2 with its last
  picture; an opaque window of ours on top covers it.
- `/opt/sys/bin/LayerManagerControl` is the layer manager's own command-line tool. It needs
  `LD_LIBRARY_PATH=/opt/sys/lib`.

The steps that put a window with id 1025 into the HUD window, as typed on the car:

    LayerManagerControl create layer 2197815296 800 480
    LayerManagerControl set layer 2197815296 render order 1025
    LayerManagerControl set surface 1025 source region 0 0 800 480
    LayerManagerControl set surface 1025 destination region 0 0 800 480
    LayerManagerControl set surface 1025 visibility 1
    LayerManagerControl set layer 2197815296 visibility 1
    LayerManagerControl set screen 1 render order 2197815296

and to undo them: both visibilities to 0, then `destroy layer 2197815296`. Layer 0x83000000 is
ours; the factory layers are 0x80, 0x81 and 0x82 followed by six more digits. Surface 1025 belongs
to the layer manager and is never destroyed.

## The code

| File | What it does |
|---|---|
| `src/hudpic.h`, `src/hudpic.c` | The picture: an 800 x 480 window with id 1025 and a software buffer, the layer steps above through `LayerManagerControl`, and the undo. `hudpic_open`, `hudpic_buffer`, `hudpic_post`, `hudpic_close`. |
| `src/hudpic_ric.h`, `src/hudpic_ric.c`, `src/hudpic_ric_frames.h` | The window on the cluster: sends the junction-view records, refreshes them every 0.3 s, and sends the factory clear at the end. |
| `src/hud_pic.c` | `hud-pic`, the test program: a lettered grid, or an 800 x 480 BMP. |

`hudpic_open` checks before it shows anything that the layer manager really moved the window to
display 2, and closes without showing it if not. Every layer command has a five second limit. If
the tool cannot be started directly it is run through the shell instead.

The window is set up in the order BMW's own startup-animation player uses. The SDK has no Screen
header, so `hudpic.c` declares the handful of calls it needs, and CMake links against a generated
stub that only names them (`tools/make_link_stub.py`); the car's own `libscreen.so.1` does the work.

## Host tests

`make test` runs `tests/test_hud_pic.py`:

- the preview build writes the picture to a BMP, so the grid and the BMP loader are checked pixel
  by pixel;
- against a loopback stand-in cluster: the records, the refresh rate, a refused record, no link;
- the car's own code path against a stand-in `libscreen` and layer tool: the window set-up order,
  the exact layer commands and their undo, opening twice in one process, and the refusal when the
  window is not on display 2.

## On the car

Build `hud-pic-qnx` (see [BUILD.md](BUILD.md)), copy it to `/dev/shmem/` and run it from a
logged-in SSH window, parked, with no route:

    /dev/shmem/hud-pic-qnx --seconds 60

The grid has columns A to H and rows 1 to 5 in 100 x 96 cells; A1 is red, B1 green, C1 blue, and a
white line runs round the outside edge. Which cells are visible tells us what part of the feed the
window shows. `--sweep` steps the picture position to see whether the cluster moves or crops by
it. `--bmp FILE` shows a picture of your own, `--no-ric` draws without opening the window,
and `--undo` removes our layer after a run that was killed.

## Not known yet

- Which part of the 800 x 480 feed the HUD and the cluster show, and what the picture position
  does. The factory sent x 137 to 155 and y 81 to 139.
- Whether the colours arrive as drawn (the grid's first three cells answer that).
- How this behaves while the factory navigation is guiding. Until that is known, a worker that
  uses this should give the window back as soon as guidance starts.
