# Scrollcase

I built Scrollcase **for my own writing**, and I hope you’ll find it useful too. The editor is fully vibe coded.

Scrollcase is a native GNOME Markdown editor written in C++17 with GTK 4 and GtkSourceView 5. Write in a single document, click an equation to edit its LaTeX, and move the caret back into the prose to typeset it. Source mode uses the same document and undo history.

![Editing a LaTeX equation in Scrollcase, previewing the result, and switching to Markdown source](docs/scrollcase-demo.gif)

## Run

From a built checkout, run `./build/scrollcase-editor` to start writing. Pass several files to open each in its own window. To open a workspace and a document together, pass the folder and file paths. Try it with the editing guide in this repo.

```sh
./build/scrollcase-editor ./docs ./docs/editing.md
```

## Try it

- In Write mode, click an equation to edit its LaTeX. Click back into the prose to see the typeset result.
- Inside an equation, type `\vx` and press **Tab** to expand it to `\boldsymbol x`.
- Press **Ctrl+/** to switch between Write and Source mode.

The [editing guide](docs/editing.md) covers shortcuts, clipboard behavior, and supported Markdown. The [math macro guide](docs/math-macros.md) explains how to add your own expansions.

## Install a Debian package

If you have a Scrollcase `.deb`, run `sudo apt install ./path/to/package.deb`, substituting the path to your file. Launch Scrollcase from the GNOME application menu or run `scrollcase-editor`.

## Build on Ubuntu 26.04

```sh
sudo apt install build-essential git pkg-config libgtk-4-dev libgtksourceview-5-dev \
    libcmark-gfm-dev libcmark-gfm-extensions-dev libpangomm-1.4-dev \
    libcairomm-1.0-dev libtinyxml2-dev libfontconfig-dev nlohmann-json3-dev
make -j8
```

The first build fetches a pinned revision of MicroTeX. The build keeps its math fonts and resources beside the executable. For a GNOME application-menu entry, run `make install`. The default installation prefix is `~/.local`. The desktop launcher uses the `scrollcase-editor` executable on your PATH.

For tests and Debian packaging instructions, see the [contributor guide](docs/contributing.md).
