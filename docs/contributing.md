# Contributor guide

## Build a Debian package

Install `dpkg-dev` and the [Ubuntu build dependencies](../README.md#build-on-ubuntu-2604). From the checkout, run `make deb` as your regular user. It prints the path to `build/scrollcase-editor_<version>_<architecture>.deb`. The package includes the GNOME launcher and math fonts and declares the runtime libraries detected on the build system.

For a new release, set the version in [the Debian changelog](../debian/changelog) before building the package.

## Checks

| Target | Coverage | Display |
| --- | --- | --- |
| `make check` | Markdown parsing, text coordinates, file formats, document sessions and macro rules | Headless |
| `make check-ui` | `check` plus in-process GTK editing and file operations | Your graphical session |
| `make check-e2e` | Catch2 scenarios driving the separate Scrollcase executable | Private Xvfb |
| `make check-all` | All three suites in sequence | Private Xvfb for the graphical tests |

For the last two targets, install these additional test dependencies on Ubuntu 26.04.

```sh
sudo apt install libcatch2-dev libatspi2.0-dev libxtst-dev libx11-dev \
    xvfb xauth dbus-daemon at-spi2-core librsvg2-common
make -j8 check-all
```

The runner gives the graphical tests isolated home and XDG directories, a private D-Bus session and a three-minute timeout per test executable. The end-to-end driver sends keyboard and mouse events through XTest and reads accessible controls through AT-SPI. Keep toolkit details in the driver so scenarios can use the same actions and assertions after editor refactors.

Pass Catch2 arguments through `E2E_ARGS`. Set `SCROLLCASE_BIN` to test an installed build. This skips building the editor for `check-e2e`.

```sh
make check-e2e E2E_ARGS=--list-tests
make check-e2e SCROLLCASE_BIN=/usr/bin/scrollcase-editor
```

For the code layout, editing pipeline and file-handling invariants, see [the architecture guide](architecture.md).
