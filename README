# ritalin

A tiny macOS command-line tool that keeps your Mac awake **and** keeps you looking active, by sending a mouse event every four minutes without actually moving the cursor.

It puts itself in the background, stops with one command, and can switch itself off after a set time, when another process exits, or when a command it wraps has finished.

```
./ritalin            # start
./ritalin time 45    # start, stop automatically after 45 minutes
./ritalin time 8h    # start, stop automatically after 8 hours
./ritalin every 90s  # start, send the event every 90 seconds instead of every 4 minutes
./ritalin wait 1234  # start, stop automatically when process 1234 exits
./ritalin run make   # stay active only while "make" runs
./ritalin stop       # stop
```

## Why not just use `caffeinate`?

macOS already ships with `caffeinate`, and if all you need is "don't go to sleep", it is the better tool. It works by asking the power manager not to sleep. It does not produce any mouse or keyboard input.

That is the gap. Anything that decides whether you are there by looking at the time since your last input still sees an idle user. Microsoft Teams is the usual example: it sets your status to "Away" after about five minutes without activity, whether or not `caffeinate` is running.

`ritalin` posts a real mouse event instead. To macOS and to the apps running on it, that is someone touching the mouse, so the idle clock starts over. By default it does this every four minutes, which stays under Teams' five.

The event is posted at the position the cursor is already in. The cursor does not move, and apps that react to mouse movement are left alone: a full-screen YouTube video, for example, does not pop up its controls.

| | `caffeinate` | `ritalin` |
|---|---|---|
| Keeps the Mac from going to sleep when idle | Yes (add `-d` to keep the display on too) | Yes |
| Counts as user activity, so Teams and similar apps don't mark you "Away" | No | Yes |
| Moves the cursor | No | No |
| Needs a permission | No | Accessibility |
| Comes with macOS | Yes | No, you build it |
| Can stay active only while another command runs | Yes (`caffeinate -i make`) | Yes (`ritalin run make`) |
| Can follow a process that is already running | Yes (`-w PID`) | Yes (`wait PID`) |
| Timer | `-t` in seconds | `time` in minutes or hours |
| Runs in the background by itself | No | Yes |

In short: use `caffeinate` when the Mac only has to stay awake, and `ritalin` when it also has to look like you are still at the keyboard.

## Requirements

- macOS
- The Xcode Command Line Tools, for `clang` (`xcode-select --install`)
- Accessibility permission for the terminal app you start it from (see [Permissions](#permissions))

## Build

```
clang -O2 -o ritalin ritalin.c -framework CoreGraphics -framework CoreFoundation
```

That produces a single `ritalin` binary. Run it from where it is, or copy it to a folder on your `PATH`.

## Usage

| Command | What it does |
|---|---|
| `ritalin` | Starts in the background and gives you the prompt back |
| `ritalin time N` | Same, and stops by itself after `N` minutes, or hours with `h` |
| `ritalin wait PID` | Same, and stops by itself when the process with that id exits |
| `ritalin every T` | Same, with `T` between mouse events instead of the default 4 minutes |
| `ritalin run COMMAND` | Runs `COMMAND` and stays active exactly as long as it runs |
| `ritalin stop` | Stops the background instance |
| `ritalin status` | Says whether the background instance is running |

Units:

- `time` counts in minutes: `time 45`. Add `h` for hours: `time 8h`. An explicit `m` is accepted too: `time 90m`.
- `every` always needs a unit, `s` for seconds or `m` for minutes: `every 30s`, `every 5m`.

`time`, `wait` and `every` can be combined in any order. With both `time` and `wait`, it stops at whichever comes first:

```
./ritalin time 45 every 90s
./ritalin wait 1234 time 2h
```

### Wrapping a command with `run`

```
./ritalin run make
./ritalin every 90s run ./long-job.sh --all
```

- Everything after `run` is the command and its arguments, so `every` has to come before it. `time` and `wait` cannot be combined with `run`.
- The command runs in the foreground, with your terminal, exactly as if you had started it directly. Its exit code is passed through, so `./ritalin run make && echo done` works as expected, and Ctrl+C interrupts the command as usual.
- A wrapped run is separate from the background instance: it is not shown by `ritalin status`, not stopped by `ritalin stop`, and several can run at once.

Good to know:

- Only one background instance runs at a time. Starting a second one is refused; run `ritalin stop` first. That is also how you change the interval of a running instance.
- It keeps running after you close the terminal window.
- It does not start again by itself after a restart.

## Permissions

macOS only lets trusted apps post mouse events. If `ritalin` is running but has no effect, open **System Settings → Privacy & Security → Accessibility** and enable the terminal app you launch it from (Terminal, iTerm, and so on), then start `ritalin` again.

## How it works

- Every four minutes, or at the interval set with `every`, it reads the cursor position and posts a mouse-move event at that same position. macOS registers input, but the cursor stays where it is.
- Plain `ritalin` forks, detaches from the terminal, and re-runs itself as a background worker.
- The worker holds a lock on `~/.ritalin.pid` for as long as it lives. `stop` and `status` check that lock, so a leftover file after a crash is harmless.
- With `wait`, the worker checks once a second whether the process still exists and exits when it is gone.
- With `run`, `ritalin` starts a worker that watches `ritalin`'s own process id, and then replaces itself with the command. The command keeps that process id, so the worker ends within about a second of the command finishing.

To change the default interval, edit `DEFAULT_INTERVAL_SEC` in `ritalin.c` and rebuild.

## Limitations

- macOS only.
- It only resets the idle timer. It does not stop the Mac from sleeping when you close the lid, and it does nothing once the screen is locked.
- `run` and `wait` follow one process. If that process hands its work to a background process and exits, `ritalin` stops with it.

## License

Public domain, under [The Unlicense](LICENSE). Use it, change it, sell it, no credit needed.
