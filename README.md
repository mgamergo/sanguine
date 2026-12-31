# Sanguine

A desktop studio for the [CSES Problem Set](https://cses.fi/problemset/), laid out like LeetCode and written in [Blood](https://blood-lang.org). It is one 5 MB program with no browser inside.

![The statement, a Python solution with lines an agent highlighted, and the test result](docs/sanguine.png)

- All 400 problems come with it and work offline, with search, filters, stars and progress.
- **Run** checks your code on the samples and on cases you add. **Submit** also records it, and sends it to CSES if you are signed in.
- Python 3 is the default. PyPy, C++, Rust, Java, C and Node.js work when their compiler or interpreter is installed.
- Notes for each problem, a stopwatch and a countdown, submission history, dark and light themes, panes you can resize or fill the window with.
- An MCP server lets an agent help you: it can read the problem and your code, point at lines, give a nudge or a hint, or propose a full fix. There is no AI in the app itself.

Without a CSES account, Submit judges on the tests saved here, which are usually only the samples. "Passes here" is not the same as accepted by CSES.

## Install

Linux on x86_64, with a Vulkan driver, SQLite, curl and Python 3. To build it you also need clang, lld, zstd, git and Rust. On Omarchy or Arch:

```sh
sudo pacman -S --needed clang lld zstd git rust sqlite curl python
bin/setup     # Blood 0.0.28 and a small build of wgpu-native, into ./vendor
bin/build
bin/install   # into ~/.local, with a launcher entry
```

PyPy is optional: `sudo pacman -S pypy3`.

## Let an agent help

```sh
claude mcp add sanguine -- ~/.local/bin/sanguine mcp
codex mcp add sanguine -- ~/.local/bin/sanguine mcp
```

Settings, Agents (MCP) has these ready to copy, the JSON for other clients, and a switch for each kind of help.

| Tool | What it does |
| --- | --- |
| `get_problem`, `get_code`, `get_results`, `list_problems` | Read the statement, your code, notes, runs and submissions |
| `highlight`, `clear_highlights` | Mark lines in your code with a short message |
| `give_nudge` | One question that makes you look in the right place |
| `give_hint` | Names the idea. It stays covered until you open it |
| `propose_fix` | The whole corrected file, shown as a diff. You accept or reject it, and Ctrl+Z undoes it |
| `check_code` | Runs code on the saved tests without touching yours |

## Where things are

Code, notes and history are in `~/.local/share/sanguine/sanguine.db`, a SQLite file. Set `SANGUINE_HOME` to use another folder. Your code runs as you, with time and memory limits but no sandbox, so only run code you trust.

`bin/pack` rebuilds the bundled problem set and `bin/fonts` the fonts.

## Licences

The problem statements are from the CSES Problem Set by Antti Laaksonen and others, [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/). Inter and JetBrains Mono are under the SIL Open Font License, and Lucide icons under the ISC License; their licences are in `assets/fonts`. Sanguine is not affiliated with CSES or LeetCode.
