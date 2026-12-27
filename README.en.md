<p align="center">
  <img src="docs/images/banner.en.svg" width="100%" alt="EZFrame: SteamOS and SteamVR on the PICO 4">
</p>

<p align="center"><a href="README.md">Русский</a> · <a href="docs/build.md">Building (Russian)</a> · <a href="docs/changes.md">All changes (Russian)</a></p>

EZFrame turns a PICO 4 into a SteamOS headset: your Steam library runs on it, and PC games stream over Steam Link. In spirit it is a home-made Steam Frame out of the headset you already have.

It grew out of [overpressure](https://github.com/overpressure/overpressure), which brought SteamOS to the PICO 4. EZFrame takes its packages and makes the system faster, sturdier and easier to live with.

> [!WARNING]
> A beta for people who accept the risk. Installing SteamOS erases the headset and may end its warranty: make the backup first. Tested on one PICO 4. Not affiliated with Valve, PICO or ByteDance.

## What got better

Each line measured on the same headset, before and after one change, at stock clocks.

| | Before | After |
|---|---|---|
| Room view over a stream | 75 fps | **90 fps** |
| VRChat on the headset: the weakest half seconds | 36 fps | **56 fps** |
| VRChat on the headset: dropped frames in 20 s | 40 | **0–1** |
| Decoding a streamed frame, with the kernel patch | 9.6–10.4 ms | **5.7 ms** |
| Controller tracking, share of one core | 39 % | **17 %** |
| A set-up room after a start in the dark | forgotten | **kept** |

## What is new

- **Night vision** in the room view, from the tracking cameras; windows and menus stay on top.
- **Furniture:** outline a sofa or a table with the laser and see it in any game.
- **Floor height** from a controller lying on the floor.
- **Lenses that stay put:** knocked by your nose, they move back by themselves.
- **Recordings and photos** of everything the eye sees.
- **Vive trackers** aligned to 2–5 mm ([kit](trackers/README.md), Russian).
- **Hand tracking:** put the controllers down and your hands appear, in the headset's menu and in PC games, fingers included. You supply the neural nets from a Quest 2 firmware ([steps](hands/README.md), Russian).
- **Decoder overclocking**, 444 to 664 MHz: a streamed frame is decoded in 4.3 ms instead of 6.1. Off after every start, needs a [kernel module](kernel/vdecboost/README.md) (Russian).
- **Settings** that look like SteamVR's own, in English and Russian.

<p align="center">
  <img src="docs/images/settings-lenses.png" width="49%" alt="The lens page">
  <img src="docs/images/settings-graphics.png" width="49%" alt="The graphics page">
</p>

## Trying it

There are no ready builds yet. Install SteamOS with overpressure, then install again with this repository's packages:

```sh
uv run python -m overpressure dev recovery
uv run python -m overpressure dev install --packages ../EZFrame/packages
```

The full steps, with the one-time switch to development mode, are in [docs/build.md](docs/build.md).

## Not here yet

Eye tracking (in the works), ready builds, other headsets. The Updates page offers overpressure's versions, which replace these changes.

## License

[The Unlicense](LICENSE) for the project's own code; files based on other projects keep their licenses: [THIRD-PARTY.md](THIRD-PARTY.md). Thanks to the authors of [overpressure](https://github.com/overpressure).
