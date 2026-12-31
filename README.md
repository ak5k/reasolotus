# ReaSolotus

* Solo bus extension to improve live mixing experience with REAPER.
* Uses discrete Mix and Solo buses (tracks) to achieve non-destructive soloing (uninterrupted output).
* Also known as Cue / PFL / Listen.
* Works by capturing solo commands and managing track routing automatically.
* Init 'hijacks' tracks routed to Main / Master, and reroutes them through Mix and Solo buses. Soloing and unsoloing then only mutes and unmutes the sends to Solo.
* Works in tandem with control surfaces, mouse, and keyboard shortcuts.
* Folder tracks (parent/child structure) are currently not supported.
* WARNING: Flattens existing parent/child structures and replaces parent send with ordinary send.
* Manual routing (e.g. grouping) can be done with sends.
* WARNING: changes REAPER default solo mode to 'ignore-routing', on Init and whenever ReaSolotus is turned on or starts turned on.
* WARNING: Init sets solo defeat on tracks that have a hardware output, and doesn't clear it.
* REAPER Master track is used as control room / headphones output.
* Mix track is main / program / PA / stream / tape output. Freely assignable to any hardware output(s).
* Creating separate live mixing projects is recommended.
* Projects need to be initialized with ReaSolotus Init Action. Then turn on the ReaSolotus action; until that, solo doesn't change what is monitored.
* Run Init again after adding tracks. Until then a new track goes only to Master, so it is heard in the control room but not in Mix.
* Re-running Init re-sanitizes all existing sends to Mix and Solo buses so channel layout changes on the Mix bus are picked up automatically.
* Tracks are soloed as PFL (post-fx).
* If no tracks are soloed then Mix is monitored.
* Muting a track also mutes its sends, except the one to Solo, and unmuting restores them. This is saved in the project, so turn ReaSolotus off before using the project without it.
* REAPER remembers whether ReaSolotus is on. Turning it on or off updates every open project.
* The project stores which sends ReaSolotus muted: as a marker on each of these sends, and as a list that older versions read. Copies of a muted track therefore also get their sends back when they are unmuted.

![image](https://i.imgur.com/jSFMUHN.gif)

## About

Each track gets assigned with a (muted) send to Solo bus. When track is soloed it's listened through this send. Perhaps 'monitoring bus' would be technically more accurate term. Similarly all top level tracks get assigned to Mix bus, which could also be thought of as a 'program out'. This is the routing which ReaSolotus manages automatically resulting in uninterrupted output while being able to monitor individual tracks, and this is also how most live mixing consoles are usually operated.

## Build and test

Needs CMake 3.28 or later. The presets are `windows` (Visual Studio 2026), `macos` and `linux`:

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux -j
```

`cmake --install build/linux` copies the plug-in to REAPER's resource folder; on Windows and macOS add `--config Debug`.
