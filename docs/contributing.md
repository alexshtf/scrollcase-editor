# Contributor guide

## Build a Debian package

Install `dpkg-dev` and the [Ubuntu build dependencies](../README.md#build-on-ubuntu-2604). From the checkout, run `make deb` as your regular user. It prints the path to `build/scrollcase-editor_<version>_<architecture>.deb`. The package includes the GNOME launcher and math fonts and declares the runtime libraries detected on the build system.

For a new release, set the version in [the Debian changelog](../debian/changelog) before building the package.

## Checks

`make check` runs parser regression tests. With a graphical session available, `make check-ui` also exercises editing across Unicode text and rendered objects, source-mode switches, undo and redo, language selection, block completion, and Files panel renaming with unsaved or externally modified documents.

For the code layout, editing pipeline and file-handling invariants, see [the architecture guide](architecture.md).
