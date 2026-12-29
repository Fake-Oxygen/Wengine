#!/usr/bin/env python3
"""TUI PTY smoke: launch, theme picker, forms, run, complete, recall, quit.

Runs `PhysicsSimApp --tui` on a real PTY (no display needed), drives it
like a user, and asserts the no-drift contract end to end:
  - boot renders the TUI title on a cursor-addressable terminal
  - F9 opens theme settings; theme preview and selection work on the PTY
  - form, sim, and signal builders switch panes, filter args, submit CLI parity
  - argument dependencies live: Ohm deselect/reselect with focus recovery
    and stale-value omission; sim csv stride refused without its endpoint,
    a cancelled solver choice, then a real stride=2 submission
  - typing `ohm 12V 3A` + Enter shows the CLI-identical `R = 4` text
  - Tab single-completes (`o` -> `ohm `) and multi-candidate popups stay loud
  - Up recalls history and re-runs byte-identical output
  - F2 palette filters (incl. no-match/backspace), F1 pinned help pages
    and closes without losing the typed line, Enter runs from pinned
    help, and palette Enter inserts the selected command (`R = 4`)
  - F10 quits with exit 0; the shared history file holds the typed line
  - scrollback search (`/` + token): prompt Ctrl-U clear, Enter confirms
    `match 1/2`, n/N wrap in both directions, Esc clears the search
  - F5 save prompt: Esc cancels (no file written), Enter writes the raw
    scrollback (both searched results) to a private temp file
  - non-TTY `--tui` refuses loudly (exit 1); `--tui extra` is usage (exit 2)

Headless/CI use: `python3 tests/tui/tui_pty_smoke.py --bin ./build/PhysicsSimApp`.
Isolated history via a temp XDG_CACHE_HOME, so CI never touches the user file.
"""
import argparse
import fcntl
import os
import pty
import select
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
from pathlib import Path

READ_CHUNK = 65536


def read_available(fd, timeout=3.0, settle=0.5):
    out = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                chunk = os.read(fd, READ_CHUNK)
            except OSError:
                break
            if not chunk:
                break
            out += chunk
            end = time.time() + settle
        elif out:
            break
    return out


def wait_for(fd, needle: bytes, timeout=6.0):
    """Drain until `needle` appears or the timeout hits. Returns all bytes seen."""
    seen = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                chunk = os.read(fd, READ_CHUNK)
            except OSError:
                break
            if not chunk:
                break
            seen += chunk
            if needle in seen:
                # Settle: one more short drain so the frame finishes drawing.
                seen += read_available(fd, timeout=0.6)
                return seen
        # Keep looping until the deadline even when idle.
    return seen


def spawn_tui(binpath, env, rows=30, cols=100):
    pid, fd = pty.fork()
    if pid == 0:
        try:
            fcntl.ioctl(1, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        except OSError:
            pass
        os.execve(binpath, [binpath, "--tui"], env)
    return pid, fd


def wait_eof(pid, fd, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.5)
        if r:
            try:
                if not os.read(fd, READ_CHUNK):
                    break
            except OSError:
                break
    _, status = os.waitpid(pid, 0)
    return os.waitstatus_to_exitcode(status)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=str(Path(__file__).resolve().parents[2] / "build" / "PhysicsSimApp"))
    args = ap.parse_args()
    binpath = os.path.abspath(args.bin)
    assert os.path.exists(binpath), f"TUI binary missing: {binpath}"

    tmp_xdg = tempfile.mkdtemp(prefix="wengine_tui_smoke_")
    env = dict(os.environ)
    env["TERM"] = "xterm"
    env.pop("NO_COLOR", None)
    env["WENGINE_TUI_THEME"] = "terminal"
    env["XDG_CACHE_HOME"] = tmp_xdg
    env["XDG_CONFIG_HOME"] = tmp_xdg
    env.pop("WENGINE_TUI_THEME", None)

    # --- full-screen session: launch / run / complete / recall / quit ---
    pid, fd = spawn_tui(binpath, env)
    try:
        boot = wait_for(fd, b"WEngine TUI", timeout=8.0)
        assert b"WEngine TUI" in boot, f"no TUI title on boot: {boot[-800:]!r}"
        print("boot ok")

        # F9 opens the theme picker. Preview Dracula with two Down presses,
        # apply it, and reopen settings to prove it remains active this run.
        os.write(fd, b"\x1b[20~")  # F9
        settings = wait_for(fd, b"Settings -- choose a color theme", timeout=6.0)
        assert b"Settings -- choose a color theme" in settings, (
            f"F9 did not open theme settings: {settings[-1200:]!r}"
        )
        os.write(fd, b"\x1bOB\x1bOB\r")  # Dracula, Enter to apply
        applied = wait_for(fd, b"theme saved: Dracula", timeout=6.0)
        assert b"theme saved: Dracula" in applied, f"theme selection failed: {applied[-1200:]!r}"
        os.write(fd, b"\x1b[20~")
        active_theme = wait_for(fd, b"Active: Dracula", timeout=6.0)
        assert b"Active: Dracula" in active_theme, f"selected theme was lost: {active_theme[-1200:]!r}"
        os.write(fd, b"\x1b")  # Escape closes settings without changing the applied theme
        time.sleep(0.3)
        read_available(fd, 1.0)
        print("F9 theme picker + apply ok")

        # F3 opens forms; the first entry is Ohm (U/I preselected). Distinctive
        # U + stale I values, deselected twice with a reselect between while I
        # is focused, pin focus recovery and stale omission in the result below.
        os.write(fd, b"\x1bOR")  # F3 in xterm application-keypad mode
        forms = wait_for(fd, b"Forms --", timeout=6.0)
        assert b"Forms --" in forms, f"F3 did not open forms: {forms[-1200:]!r}"
        os.write(fd, b"\r")
        opened = wait_for(fd, b"Arguments", timeout=6.0)
        assert b"Arguments" in opened, f"Ohm argument pane missing: {opened[-1600:]!r}"
        assert b"computed" in opened and b"derived" in opened, (
            f"invalid/derived arguments were not marked: {opened[-1600:]!r}"
        )
        os.write(fd, b"\x1524.8V\x1bOB\x15999A")  # U=24.8V; Down to I; stale I=999A
        os.write(fd, b"\x02\x1bOC")  # Ctrl-B, Right pane
        focused = wait_for(fd, b"argument choices pane", timeout=4.0)
        assert b"argument choices pane" in focused, f"pane switch failed: {focused[-1200:]!r}"
        os.write(fd, b"\x1bOB ")  # Down to Current (I); deselect
        deselected = wait_for(fd, b"deselected", timeout=6.0)
        assert b"deselected" in deselected, f"I did not deselect: {deselected[-1200:]!r}"
        os.write(fd, b" ")  # reselect the same argument; its argv entry returns
        reselected = wait_for(fd, b"--i 999A", timeout=6.0)
        assert b"--i 999A" in reselected, f"I did not reselect: {reselected[-1200:]!r}"
        os.write(fd, b" ")  # deselect it again; the focused field hides
        deselected = wait_for(fd, b"deselected", timeout=6.0)
        assert b"deselected" in deselected, f"I did not deselect again: {deselected[-1200:]!r}"
        # Focus must recover to U: this retype only reaches the argv (and
        # the 3.1 A result below) when it lands on the U field, not on I.
        # (Typed chars emit one per frame, so sync on the pane status.)
        os.write(fd, b"\x02\x1bOD\x1512.4V")  # builder pane; Ctrl-U; U=12.4V
        builder_pane = wait_for(fd, b"command builder pane", timeout=6.0)
        assert b"command builder pane" in builder_pane, (
            f"builder pane did not activate: {builder_pane[-1200:]!r}"
        )
        os.write(fd, b"\x02\x1bOC\x1bOB ")  # Right pane; Down to Resistance (R); select
        r_selected = wait_for(fd, b"R --r:", timeout=6.0)
        assert b"R --r:" in r_selected, f"R did not select: {r_selected[-1200:]!r}"
        os.write(fd, b"\x02\x1bOD4Ohm\r")  # Back to builder, enter R, run (U+R only)
        form_result = wait_for(fd, b"I = 3.1 A", timeout=8.0)
        assert b"I = 3.1 A" in form_result, (
            f"builder did not submit the U+R pair (stale I leaked?): {form_result[-2000:]!r}"
        )
        print("dynamic Ohm form + deselect/reselect + focus recovery + stale omission ok")
        os.write(fd, b"\x1b")  # back to forms list
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\x1bOB\r")  # select and open S0
        s0_rate = wait_for(fd, b"Arguments: rate", timeout=6.0)
        assert b"Arguments: rate" in s0_rate, (
            f"S0 rate profile missing: {s0_rate[-1600:]!r}"
        )
        assert b"Meter constant" in s0_rate, f"S0 required arguments missing: {s0_rate[-1600:]!r}"
        # Change the mode in the builder and ensure the right pane switches to
        # that mode's rules (energy is incompatible with the power+time branch).
        os.write(fd, b"\x15pulses")  # Ctrl-U clears mode; type pulses
        s0_pulses = wait_for(fd, b"invalid", timeout=6.0)
        assert b"invalid" in s0_pulses and b"Energy" in s0_pulses, (
            f"S0 mode profile did not update: {s0_pulses[-1600:]!r}"
        )
        print("mode-specific S0 argument profile ok")
        os.write(fd, b"\x1b\x1b")  # form -> list -> main view
        time.sleep(0.4)
        read_available(fd, 1.0)

        # F4 opens run builders; sim is the first entry. It uses the same
        # two-pane pattern: projectile shows gravity but hides the
        # signal-only UART family; switching the solver to signal flips that.
        os.write(fd, b"\x1bOS")  # F4
        builders = wait_for(fd, b"Run builders --", timeout=6.0)
        assert b"Run builders --" in builders, f"F4 did not open builders: {builders[-1200:]!r}"
        os.write(fd, b"\r")  # open sim run (first entry)
        sim_open = wait_for(fd, b"Arguments: projectile", timeout=6.0)
        assert b"Arguments: projectile" in sim_open, (
            f"sim argument pane missing: {sim_open[-1600:]!r}"
        )
        assert b"gravity" in sim_open, "projectile should expose gravity"
        assert b"uart" not in sim_open, "projectile should hide signal-only uart"
        # Stride without its endpoint: csv stride (10 Downs from steps in
        # the projectile rows) is blocked until csv file is selected.
        stride_path = os.path.join(tmp_xdg, "stride.csv")
        os.write(fd, b"\x02\x1bOC" + b"\x1bOB" * 10 + b" ")  # right pane; stride; Space
        blocked = wait_for(fd, b"needs csv file first", timeout=6.0)
        assert b"needs csv file first" in blocked, (
            f"blocked stride gave no feedback: {blocked[-1600:]!r}"
        )
        # Cancel a solver choice (move to signal, Esc): the real
        # submission below must still run projectile.
        os.write(fd, b"\x02\x1bOD ")  # builder pane; Space on the solver field
        dialog = wait_for(fd, b"-- choose", timeout=6.0)
        assert b"projectile" in dialog and b"signal" in dialog, (
            f"solver choice dialog missing options: {dialog[-2000:]!r}"
        )
        os.write(fd, b"\x1bOB\x1b")  # Down to signal; Esc cancels
        cancelled = wait_for(fd, b"cancelled", timeout=6.0)
        assert b"cancelled" in cancelled, f"solver choice did not cancel: {cancelled[-1200:]!r}"
        # Select the endpoint, then the stride, and submit for real.
        os.write(fd, b"\x02\x1bOC\x1bOA ")  # right pane; Up to csv file; select
        endpoint = wait_for(fd, b"csv file --emit-csv:", timeout=6.0)
        assert b"csv file --emit-csv:" in endpoint, f"csv file did not select: {endpoint[-1200:]!r}"
        os.write(fd, b"\x02\x1bOD" + stride_path.encode())  # builder pane; csv field is focused
        os.write(fd, b"\x02\x1bOC\x1bOB ")  # right pane; Down to csv stride; select
        stride_sel = wait_for(fd, b"csv stride --emit-csv-stride:", timeout=6.0)
        assert b"csv stride --emit-csv-stride:" in stride_sel, (
            f"csv stride did not select: {stride_sel[-1200:]!r}"
        )
        os.write(fd, b"\x02\x1bOD2\r")  # builder pane; stride value; run
        sim_result = wait_for(fd, b"stride=2", timeout=10.0)
        assert b"stride=2" in sim_result and b"solver=projectile" in sim_result, (
            f"submitted command wrong (cancel leaked?): {sim_result[-2000:]!r}"
        )
        assert os.path.exists(stride_path), f"submitted sim run wrote no csv: {stride_path}"
        print("sim stride-needs-endpoint + choice cancel + submit ok")
        os.write(fd, b"\x1b")  # back to builders list
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\r")  # reopen sim run; the solver field is focused again
        sim_reopen = wait_for(fd, b"Arguments: projectile", timeout=6.0)
        assert b"Arguments: projectile" in sim_reopen, (
            f"sim builder did not reopen: {sim_reopen[-1600:]!r}"
        )
        os.write(fd, b"\x15signal")  # solver selector is the focused first field
        # NOTE: only the kind word is redrawn on a profile switch, so match
        # the redrawn fragment, not the full header line.
        sim_signal = wait_for(fd, b"signal (Ctrl+B, Right)", timeout=6.0)
        assert b"signal (Ctrl+B, Right)" in sim_signal, (
            f"sim signal profile missing: {sim_signal[-1600:]!r}"
        )
        assert b"uart" in sim_signal, "signal solver should expose uart"
        assert b"gravity" not in sim_signal, "signal solver should hide gravity"
        print("sim builder panes + solver-profile switching ok")
        os.write(fd, b"\x1b")  # back to builders list
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\x1bOB\r")  # select and open sig run
        sig_open = wait_for(fd, b"Arguments: sine", timeout=6.0)
        assert b"Arguments: sine" in sig_open, (
            f"sig argument pane missing: {sig_open[-1600:]!r}"
        )
        assert b"duty" not in sig_open, "sine should not expose square/pulse duty"
        # Enum-choice dialog: Space on the kind field lists kinds, Esc
        # cancels and keeps the current value for the typed path below.
        os.write(fd, b" ")
        kind_dialog = wait_for(fd, b"-- choose", timeout=6.0)
        assert b"sine" in kind_dialog and b"square" in kind_dialog, (
            f"kind choice dialog missing options: {kind_dialog[-2000:]!r}"
        )
        os.write(fd, b"\x1b")  # Esc cancels
        kind_cancelled = wait_for(fd, b"cancelled", timeout=6.0)
        assert b"cancelled" in kind_cancelled, (
            f"kind dialog did not cancel: {kind_cancelled[-1200:]!r}"
        )
        os.write(fd, b"\x15square")  # kind selector is the focused first field
        square_profile = wait_for(fd, b"duty", timeout=6.0)
        assert b"duty" in square_profile, (
            f"square profile did not expose duty: {square_profile[-1600:]!r}"
        )
        os.write(fd, b"\x02\x1bOC\x1bOB\x1bOB ")  # right pane; choose offset
        time.sleep(0.3)
        os.write(fd, b"\x02\x1bOD1V\r")  # left pane; enter offset and run
        sig_result = wait_for(fd, b"sig run: kind=square", timeout=8.0)
        assert b"sig run: kind=square" in sig_result, (
            f"signal builder did not submit: {sig_result[-2000:]!r}"
        )
        print("signal builder panes + argument selection ok")
        os.write(fd, b"\x1b\x1b")  # builder -> list -> main view
        time.sleep(0.4)
        read_available(fd, 1.0)

        os.write(fd, b"ohm 12V 3A\r")
        ran = wait_for(fd, b"R = 4", timeout=8.0)
        assert b"R = 4" in ran, f"ohm run missing CLI-identical text: {ran[-2000:]!r}"
        print("run ok (byte-identical ohm text)")

        # Single-candidate Tab: `o` completes to `ohm ` with a status note.
        os.write(fd, b"\x15")  # Ctrl-U: clear the input line first
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"o\t")
        completed = wait_for(fd, b"completed", timeout=6.0)
        assert b"completed" in completed, f"no single-complete status: {completed[-1200:]!r}"
        # The input redraw is incremental (`o` was already drawn, Tab appends
        # `hm `), so the status line is the stable signal, not one contiguous
        # `ohm` byte run.
        print("complete (single) ok")
        os.write(fd, b"\x15")
        time.sleep(0.3)
        read_available(fd, 1.0)

        # Multi-candidate Tab: `s` lists s0/sim/sig loudly above the input.
        os.write(fd, b"s\t")
        multi = wait_for(fd, b"completions", timeout=6.0)
        if b"completions" not in multi:
            multi += wait_for(fd, b"candidates", timeout=3.0)
        assert b"completions" in multi or b"candidates" in multi, (
            f"no multi-complete popup status: {multi[-1200:]!r}"
        )
        print("complete (multi) ok")
        os.write(fd, b"\x15")
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\x1b")  # Esc dismisses the transient popup
        time.sleep(0.3)
        read_available(fd, 1.0)

        # History recall: Up re-enters the ohm line; Enter re-runs it.
        # (Application-cursor `SS3 A`: ncurses enables application mode with
        # keypad(TRUE), so plain `CSI A` arrives as literal `[A` instead.)
        os.write(fd, b"\x1bOA")
        time.sleep(0.6)
        recalled = read_available(fd, 2.0)
        assert b"ohm" in recalled, f"Up did not recall history: {recalled[-1200:]!r}"
        os.write(fd, b"\r")
        rerun = wait_for(fd, b"R = 4", timeout=8.0)
        assert b"R = 4" in rerun, f"history re-run missing text: {rerun[-2000:]!r}"
        print("history recall ok")

        # F2 palette + pinned F1 help: a partially typed command must
        # survive palette -> help -> Esc, then run from the pinned help.
        os.write(fd, b"ohm 12V")
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\x1bOQ")  # F2 palette (SS3 Q in application mode)
        palette = wait_for(fd, b"Commands -- type to filter", timeout=6.0)
        assert b"Commands -- type to filter" in palette, (
            f"F2 did not open the palette: {palette[-1200:]!r}"
        )
        assert b"palette --" in palette, f"palette status missing: {palette[-1200:]!r}"
        os.write(fd, b"simm")
        no_match = wait_for(fd, b"(no match)", timeout=6.0)
        assert b"(no match)" in no_match, (
            f"over-filtered palette did not say no match: {no_match[-1200:]!r}"
        )
        os.write(fd, b"\r")  # Enter on an empty view stays in the palette
        no_match_enter = wait_for(fd, b"keep typing", timeout=6.0)
        assert b"keep typing" in no_match_enter, (
            f"Enter on no match did not stay loud: {no_match_enter[-1200:]!r}"
        )
        os.write(fd, b"\x7f")  # Backspace: filter back to `sim`
        filtered = wait_for(fd, b"sim - Run stepped simulation", timeout=6.0)
        assert b"sim - Run stepped simulation" in filtered, (
            f"palette filter did not narrow to sim: {filtered[-1200:]!r}"
        )
        print("palette filter ok")

        # F1 from the palette pins help for the selected command. `sim`
        # help is multi-page at this size: PgDn reaches the defaults tail
        # (absent from page one), PgUp returns to the opening lines.
        os.write(fd, b"\x1bOP")  # F1 help for the selected command
        help_top = wait_for(fd, b"help sim", timeout=6.0)
        assert b"help sim" in help_top, f"F1 did not open sim help: {help_top[-1200:]!r}"
        assert b"sim run [--solver" in help_top, (
            f"sim help first page missing: {help_top[-1600:]!r}"
        )
        assert b"Defaults: steps=100" not in help_top, "sim help tail already on first page"
        paged = b""
        for _ in range(8):
            os.write(fd, b"\x1b[6~")  # PgDn
            paged = wait_for(fd, b"Defaults: steps=100", timeout=2.0)
            if b"Defaults: steps=100" in paged:
                break
        assert b"Defaults: steps=100" in paged, (
            f"PgDn did not reach sim help tail: {paged[-1200:]!r}"
        )
        paged = b""
        for _ in range(8):
            os.write(fd, b"\x1b[5~")  # PgUp
            paged = wait_for(fd, b"sim run [--solver", timeout=2.0)
            if b"sim run [--solver" in paged:
                break
        assert b"sim run [--solver" in paged, (
            f"PgUp did not return to sim help top: {paged[-1200:]!r}"
        )
        os.write(fd, b"\x1b")  # Esc closes pinned help onto the prompt
        closed = wait_for(fd, b"ready", timeout=6.0)
        assert b"ready" in closed, f"Esc did not close help: {closed[-1200:]!r}"
        print("pinned help paging + Esc close ok")

        # The typed `ohm 12V` survived: F1 pins ohm help (its topic comes
        # from the preserved first token), and finishing the line inside
        # the pinned pane + Enter runs it and closes the pane.
        os.write(fd, b"\x1bOP")  # F1 context help from the main view
        pinned = wait_for(fd, b"help ohm", timeout=6.0)
        assert b"help ohm" in pinned, (
            f"F1 lost the typed command topic: {pinned[-1200:]!r}"
        )
        assert b"ohm --u 12V --r 4Ohm" in pinned, (
            f"ohm help topic wrong: {pinned[-1600:]!r}"
        )
        os.write(fd, b" 3A\r")
        pinned_run = wait_for(fd, b"R = 4", timeout=8.0)
        assert b"R = 4" in pinned_run, (
            f"pinned-help run did not preserve + run the typed line: {pinned_run[-2000:]!r}"
        )
        print("run from pinned help ok (partial line preserved)")

        # Palette Esc closes without inserting; reopening and pressing
        # Enter inserts the selected command -- only appending the
        # arguments may then run (nothing else was typed on that line).
        os.write(fd, b"\x1bOQ")  # F2 palette
        palette = wait_for(fd, b"Commands -- type to filter", timeout=6.0)
        assert b"Commands -- type to filter" in palette, (
            f"F2 did not reopen the palette: {palette[-1200:]!r}"
        )
        os.write(fd, b"\x1b")  # Esc closes the palette
        # The status redraw is incremental (`palette -- ...` -> `palette
        # closed` shares a prefix); match its suffix plus a scrollback
        # line from the main-view redraw, not the full phrase.
        pal_closed = wait_for(fd, b"closed", timeout=6.0)
        assert b"closed" in pal_closed and b"> ohm 12V 3A" in pal_closed, (
            f"Esc did not close the palette: {pal_closed[-1200:]!r}"
        )
        os.write(fd, b"\x1bOQ")  # F2 palette again
        palette = wait_for(fd, b"Commands -- type to filter", timeout=6.0)
        assert b"Commands -- type to filter" in palette, (
            f"F2 did not reopen the palette: {palette[-1200:]!r}"
        )
        os.write(fd, b"ohm")
        time.sleep(0.3)
        read_available(fd, 1.0)
        os.write(fd, b"\r")
        inserted = wait_for(fd, b"inserted `ohm`", timeout=6.0)
        assert b"inserted `ohm`" in inserted, (
            f"palette Enter did not insert ohm: {inserted[-1200:]!r}"
        )
        os.write(fd, b"12V 3A\r")
        insert_run = wait_for(fd, b"R = 4", timeout=8.0)
        assert b"R = 4" in insert_run, (
            f"inserted ohm command did not run: {insert_run[-2000:]!r}"
        )
        print("palette insertion ok")

        # Scrollback search over two known results sharing one token:
        # both ohm runs print `R = 3.14286 Ohm` (22/7 and 44/14), a line
        # that occurs nowhere else in this session's scrollback.
        os.write(fd, b"ohm 22V 7A\r")
        run1 = wait_for(fd, b"R = 3.14286", timeout=8.0)
        assert b"R = 3.14286" in run1, f"first token run missing: {run1[-2000:]!r}"
        os.write(fd, b"ohm 44V 14A\r")
        run2 = wait_for(fd, b"P = 616 W", timeout=8.0)
        assert b"P = 616 W" in run2, f"second token run missing: {run2[-2000:]!r}"
        os.write(fd, b"/R = 3.14286")
        prompt = wait_for(fd, b"(Enter: find, Esc: cancel)", timeout=6.0)
        assert b"(Enter: find, Esc: cancel)" in prompt, (
            f"search prompt did not open: {prompt[-1200:]!r}"
        )
        # Ctrl-U clears the prompt query; only the retyped token may match.
        os.write(fd, b"\x15R = 3.14286\r")
        found = wait_for(fd, b"match 1/2 for `R = 3.14286`", timeout=6.0)
        assert b"match 1/2 for `R = 3.14286`" in found, (
            f"Enter did not confirm match 1/2: {found[-1600:]!r}"
        )
        # n/N rewrite only the match digits (single-cell diffs), so the
        # phrase never re-emits contiguously; a one-line run rewrites the
        # status bar and the full match suffix with it.
        for key, want in ((b"n", b"match 2/2"), (b"n", b"match 1/2"),
                          (b"N", b"match 2/2"), (b"N", b"match 1/2")):
            os.write(fd, key + b"ohm 12V 3A\r")
            nav = wait_for(fd, want + b" for `R = 3.14286`", timeout=8.0)
            assert want + b" for `R = 3.14286`" in nav, (
                f"{key!r} did not navigate to {want!r}: {nav[-1600:]!r}"
            )
        os.write(fd, b"\x1b")  # Esc clears the search
        cleared = wait_for(fd, b"search cleared", timeout=6.0)
        assert b"search cleared" in cleared, f"Esc did not clear search: {cleared[-1200:]!r}"
        print("scrollback search (prompt clear, n/N wraps, Esc clear) ok")

        # F5 save: cancel first (no file may appear), then a real save
        # into a private temp dir holding both searched results.
        save_dir = tempfile.mkdtemp(prefix="wengine_tui_save_")
        cancel_path = os.path.join(save_dir, "cancel.txt")
        saved_path = os.path.join(save_dir, "saved.txt")
        os.write(fd, b"\x1b[15~")  # F5
        prompt = wait_for(fd, b"save pane to:", timeout=6.0)
        assert b"save pane to:" in prompt, f"F5 did not open save prompt: {prompt[-1200:]!r}"
        os.write(fd, b"\x15" + cancel_path.encode() + b"\x1b")  # Ctrl-U path, Esc cancels
        cancelled = wait_for(fd, b"save cancelled", timeout=6.0)
        assert b"save cancelled" in cancelled, f"Esc did not cancel save: {cancelled[-1200:]!r}"
        assert not os.path.exists(cancel_path), f"cancelled save wrote {cancel_path}"
        os.write(fd, b"\x1b[15~")  # F5 again; path still holds the cancel target
        prompt = wait_for(fd, b"save pane to:", timeout=6.0)
        assert b"save pane to:" in prompt, f"F5 did not reopen save prompt: {prompt[-1200:]!r}"
        os.write(fd, b"\x15" + saved_path.encode() + b"\r")
        saved = wait_for(fd, b"saved ", timeout=6.0)
        assert b"saved " in saved, f"F5 Enter did not save: {saved[-1600:]!r}"
        assert os.path.exists(saved_path), f"saved scrollback missing: {saved_path}"
        with open(saved_path, encoding="utf-8", errors="replace") as f:
            saved_lines = f.read().splitlines()
        assert saved_lines.count("R = 3.14286 Ohm") == 2, (
            f"saved file does not hold exactly both results: {saved_lines[-12:]!r}"
        )
        assert "> ohm 22V 7A" in saved_lines and "> ohm 44V 14A" in saved_lines, (
            f"saved file missing a searched command: {saved_lines[-12:]!r}"
        )
        assert "P = 154 W" in saved_lines and "P = 616 W" in saved_lines, (
            f"saved file missing a full result: {saved_lines[-12:]!r}"
        )
        print("F5 save cancel (no file) + save (both results) ok")

        os.write(fd, b"\x1b[21~")  # F10
        rc = wait_eof(pid, fd, timeout=10.0)
        assert rc == 0, f"TUI quit exit {rc}, want 0"
        print("quit (F10) ok")
    finally:
        try:
            os.close(fd)
        except OSError:
            pass

    # Shared history file: the TUI appends to the same REPL location.
    hist = os.path.join(tmp_xdg, "wengine", "history")
    assert os.path.exists(hist), f"shared history file missing: {hist}"
    with open(hist, encoding="utf-8", errors="replace") as f:
        body = f.read()
    assert "ohm 12V 3A" in body, f"history missing typed line: {body[-500:]!r}"
    print("history-file sharing ok")

    theme_file = os.path.join(tmp_xdg, "wengine", "tui-theme")
    assert os.path.exists(theme_file), f"theme preference missing: {theme_file}"
    with open(theme_file, encoding="ascii") as f:
        assert f.read() == "dracula\n"

    # A fresh process, with no env override, must load the selected theme.
    pid, fd = spawn_tui(binpath, env)
    try:
        boot = wait_for(fd, b"WEngine TUI", timeout=8.0)
        assert b"WEngine TUI" in boot, f"TUI did not restart: {boot[-800:]!r}"
        os.write(fd, b"\x1b[20~")  # F9
        active = wait_for(fd, b"Active: Dracula", timeout=6.0)
        assert b"Active: Dracula" in active, f"theme did not persist: {active[-1200:]!r}"
        os.write(fd, b"\x1b[21~")  # F10
        rc = wait_eof(pid, fd, timeout=10.0)
        assert rc == 0, f"restart-session TUI quit exit {rc}, want 0"
    finally:
        try:
            os.close(fd)
        except OSError:
            pass
    print("theme preference survives restart")

    # Non-TTY refusal (exit 1) and extra-args usage error (exit 2): no PTY.
    p1 = subprocess.run([binpath, "--tui"], stdin=subprocess.DEVNULL,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
    assert p1.returncode == 1, f"non-TTY --tui exit {p1.returncode}, want 1"
    assert b"interactive terminal" in p1.stderr, f"no refusal text: {p1.stderr[-300:]!r}"
    print("non-TTY refusal ok")

    p2 = subprocess.run([binpath, "--tui", "extra"], stdin=subprocess.DEVNULL,
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
    assert p2.returncode == 2, f"--tui extra exit {p2.returncode}, want 2"
    assert b"Usage" in p2.stderr, f"no usage text: {p2.stderr[-300:]!r}"
    print("extra-args usage ok")

    print("PTY TUI-7 SMOKE: OK")


if __name__ == "__main__":
    main()
