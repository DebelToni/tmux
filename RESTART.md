# In-place tmux upgrades (experimental, Linux)

`restart-server` is for changing the executable **after the server is already running this fork**. Stock tmux has no compatible export command. Replacing a file or attaching with a newer client does not upgrade a running server. Moving a session to a different server is not supported.

## Procedure

Use an independent shell outside the server. Keep an independent recovery copy of important work, drain launchers and automation, and retain both binaries. Use immutable, versioned executable paths. Never replace a file in use by writing over its inode. **Only run trusted builds**, even for rehearsal: they receive the server's environment, terminal data and open descriptors. These are not sandboxed plugins.

Example for an isolated test server, using paths to two builds of this fork:

```sh
old=/absolute/path/to/first/tmux
new=/absolute/path/to/second/tmux
d=$(mktemp -d)
"$old" -S "$d/server" -f /dev/null new-session -d -s example 'exec cat'
server() { "$old" -N -S "$d/server" "$@"; }
server list-panes -a -F '#{pid} #{session_id} #{window_id} #{pane_id} #{pane_pid} #{pane_tty}'
server restart-server -n -b "$new"
# After a successful rehearsal and with all clients detached:
server restart-server -b "$new"
"$new" -N -S "$d/server" list-panes -a -F '#{pid} #{session_id} #{window_id} #{pane_id} #{pane_pid} #{pane_tty}'
"$new" -N -S "$d/server" kill-server
rm -rf -- "$d"
```

Compare identities, verify `/proc/<server-pid>/exe` against the intended file, and check output and input before reopening automation. Omit `-b` for a self-test of the running image. An intentional downgrade also needs a successful rehearsal in that direction. Never use `-b` with stock tmux. A failed or interrupted CLI is not evidence that the old server is still in place: recheck its identity before retrying.

## Contract

* Linux with `/proc`, `memfd_create`, file sealing, `close_range(CLOSE_RANGE_CLOEXEC)` and executable-by-FD support. Tested on Linux arm64 with libevent 2.1, without systemd **socket activation**, utempter or sixel. A foreground `tmux -D` process can be managed by a service manager. An external watchdog must allow for the pause.
* Use a named listener with an absolute path and an executable owned by the server user or root, not set-ID or group/other writable. Invoke as the owner in a single non-control CLI command. Rehearsal permits attached users. Actual replacement requires **all** clients detached, including control mode. Reconnect afterwards. Wait for config loading, other commands, tmux jobs, `wait-for` locks, pipes, pane prompts, pending resizes and uncollected terminal exits to settle. Custom server ACLs and monitor hooks are unsupported. Running programs inside panes do not have to exit.
* Sessions, groups, window links, IDs, pane PIDs, PTYs, layouts, options, key tables, ordinary hooks, environments, paste buffers, terminal grids, history, styles, alternate screens and parser state are checkpointed. On adoption the configuration is **not** sourced again. This avoids starting duplicate programs or restoring an unrelated workspace. New defaults do not override existing options.
* Manual session positions survive replacement. A build predating `swap-session` cannot read a customized order, so its rehearsal will fail without changing the running server. To intentionally discard that order before a downgrade, use `swap-session -R` and rehearse again. Stock Resurrect does not store these positions.
* Expect loss of transient UI state (copy mode, selections, searches, menus, client navigation state), message logs and in-memory prompt history not saved by `history-file`. This is not a general process snapshot or crash-proof persistence service. Test application-specific ownership and uncommon terminal features separately.
* Server I/O pauses for encoding, candidate rehearsal and adoption. PTYs exert backpressure, so high-volume programs may block and clients can time out. Rehearsal also pauses the server. Schedule a maintenance window; idle memory headroom must accommodate the original, a reconstructed server, the sealed checkpoint and temporary decode buffers. Limits include a 32-bit checkpoint length, a 1 MiB single-field bound for many metadata fields and 10,000 cells per dimension. Limits are not a guarantee of safe memory use. If validation or the rehearsal fails, fix the reason instead of weakening checks or clearing history.

## Failure stages

The command stops dispatch inside the existing command queue. A child encodes a sealed, anonymous checkpoint, then executes the pinned candidate and reconstructs the server without dispatching terminal I/O. Only a confirmed reconstruction permits the original process to replace its image. Linux preserves its PID, child relationships and the listening socket. The CLI gets its reply from the restored image. No persistent restart helper runs during normal use.

If the first exec fails the old process continues. If adoption returns a handled restore error, the process tries the original executable by FD with the same checkpoint and reports failure, even if rollback succeeds. Do not equate this with automatic recovery from arbitrary crashes, machine failure, resource exhaustion or incompatible versions.

If the parent dies before releasing a ready rehearsal, a process named `tmux-standby` can retain the terminal masters. It deliberately does not serve the socket. **Do not start a second server or signal by name.** Keep automation fenced. Check the original PID has died, verify the standby is the unique owner of the expected listener and terminal masters, and verify its executable and process start time. Only after accepting a different PID and loss of child parentage, send `SIGUSR1` to that exact standby to enter its event loop. Applications with PID-bound ownership and child exit handling require separate recovery. A process manager that terminates the whole cgroup can prevent this last resort.

## Sources and testing

The checkpoint work builds on [Alexandre Fiori's restart prototype](https://github.com/fiorix/tmux/tree/f6f43a86b4350f49bca1e74780e2aec73977682b) and [tmux discussion #5693](https://github.com/tmux/tmux/issues/5693). The packed grids, command and key-table encoding, and Linux adoption path in this fork are not a compatibility promise to that prototype. Run `regress/restart-*.sh` from `regress/` using a fresh HOME and an absolute `TEST_TMUX` path; use a disposable system for the broader upstream suite. Include a realistic history volume, continuous output and child exits in release rehearsals. Do not test by upgrading a production server.
