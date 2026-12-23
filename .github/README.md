# tmux 3.8a-toni

Personal fork based on the upstream **3.8a** release. `main` contains the fork;
`master` is an upstream snapshot. It needs no custom configuration.

* In `choose-tree -s -O index`, move a session with **K / J** or **Shift+Up / Shift+Down**.
  The cursor follows the session. Its windows, IDs and running programs stay put.
  `swap-session -s work -t personal` exchanges any two positions, `list-sessions -O index`
  shows the order, and `swap-session -R` resets it. Other sort modes are independent.
* Expanding a session in `choose-tree` scrolls to show its windows when they
  would be clipped, keeping the session selected and retaining the preview.
* On Linux, `restart-server` can replace the server executable while pane
  processes keep running. **Read [the operating limits](../RESTART.md) first.**
  This is experimental and cannot upgrade a running stock tmux server.

Build from this checkout with `sh autogen.sh && ./configure && make`.
The binary packages and release tarballs described below are upstream tmux.

## Upstream overview

tmux is a terminal multiplexer: it enables a number of terminals to be created,
accessed, and controlled from a single screen. tmux may be detached from a
screen and continue running in the background, then later reattached.

This release runs on OpenBSD, FreeBSD, NetBSD, Linux, macOS and Solaris.

## Dependencies

tmux depends on [libevent](https://libevent.org) 2.x, available from [this
page](https://github.com/libevent/libevent/releases/latest).

It also depends on [ncurses](https://www.gnu.org/software/ncurses/), available
from [this page](https://invisible-mirror.net/archives/ncurses/).

To build tmux, a C compiler (for example gcc or clang), make, pkg-config and a
suitable yacc (yacc or bison) are needed.

## Installation

### Binary packages

Some platforms provide binary packages for tmux, although these are sometimes
out of date. Examples are listed on
[this page](https://github.com/tmux/tmux/wiki/Installing).

### From release tarball

To build and install tmux from a release tarball, use:

~~~bash
./configure && make
sudo make install
~~~

tmux can use the utempter library to update utmp(5), if it is installed - run
configure with `--enable-utempter` to enable this.

For more detailed instructions on building and installing tmux, see
[this page](https://github.com/tmux/tmux/wiki/Installing).

### From version control

To get and build the latest from version control - note that this requires
`autoconf`, `automake` and `pkg-config`:

~~~bash
git clone --branch main https://github.com/DebelToni/tmux.git
cd tmux
sh autogen.sh
./configure && make
~~~

## Contributing

Report fork-specific problems to the fork, not upstream. For **upstream**
bug reports, feature suggestions and contributions:

tmux-users@googlegroups.com

Or open a GitHub issue or pull request. **Please read [this
document](CONTRIBUTING.md) before opening an issue.**

There is [a list of suggestions for contributions](https://github.com/tmux/tmux/wiki/Contributing).
Please feel free to ask on the mailing list if you're thinking of working on something or need
further information.

## Documentation

For documentation on using tmux, see the tmux.1 manpage. View it from the
source tree with:

~~~bash
nroff -mdoc tmux.1|less
~~~

A small example configuration is in `example_tmux.conf`.

And a bash(1) completion file at:

https://github.com/scop/bash-completion/blob/main/completions-core/tmux.bash

For debugging, run tmux with `-v` or `-vv` to generate server and client log
files in the current directory.

## Support

The tmux mailing list for general discussion and bug reports is:

https://groups.google.com/forum/#!forum/tmux-users

Subscribe by sending an email to:

tmux-users+subscribe@googlegroups.com
