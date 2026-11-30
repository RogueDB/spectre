# Spectre

A zero-configuration, native C++ terminal code editor engineered for speed, low memory overhead, and parallel human-and-AI development. 

Spectre eliminates plugin ecosystems, dotfile maintenance, and external daemon bloat by bundling AST syntax intelligence, repository-wide autocompletion, branching undo history, and Jujutsu (`jj`) workspace sandboxing directly into a single binary.

---

## Why Spectre?

Modern editor setups routinely consume hundreds of megabytes—or gigabytes—of RAM across scripting VMs, plugins, and external language servers. Spectre runs as a self-contained native appliance with deterministic defaults out of the box.

| Metric (Spectre's 1.6 MB C++ Repo) | Neovim + `clangd` | Spectre |
| :--- | :--- | :--- |
| **Editor Base RSS** | 110 MB | **65 MB** *(includes live index & undo DAG)* |
| **Language Server Overhead** | 589 MB (`clangd`) | **222 KB** *(in-process AST & symbol engine)* |
| **Total Memory Footprint** | **~699 MB** | **67 MB** |

---

## Core Features

### Ready Out of the Box
* **Zero Configuration:** Frozen, standardized leader-key workflow with no scripting VMs, plugin managers, or configuration files to maintain.
* **Branching Undo/Redo History:** Non-linear transaction DAG supporting rewind, replay, branch splitting, and 3-way merging—scoped to your active Jujutsu revision.
* **Native Multi-Cursor Editing:** Place, spawn, and deselect cursors anywhere in a buffer with dynamic single and per-cursor clipboards.
* **Fast Search & Navigation:** Built-in fuzzy file/buffer finder and ripgrep-backed search and replace across active buffers, open buffers, and repository files.
* **Tags & Macros:** Line-level bookmark tags with instant slot jumping and recordable command macros accessible via navigable menus.
* **Cross-Platform Terminal Support:** Native Linux and Windows support with full Kitty keyboard protocol integration.

### Multi-Language Code Intelligence
* **Tree-Sitter Syntax Highlighting:** Native parsing for **C, C++, C#, Java, JavaScript, Python, Rust, Go, and Protobuf**.
* **Repository-Wide Autocompletion & Definitions:** Context-aware suggestions and declaration/implementation lookups powered by local file ASTs and project dependency graphs.

### Concurrency & AI Agent Architecture
* **Isolated Workspaces:** Native multi-window tiling and workspace management to isolate work across multiple repositories or concurrent AI agents.
* **Jujutsu (`jj`) & Agent Integration *(Active Roadmap)*:**
  * Automatic buffer persistence synced to `jj` working-copy commits and isolated `jj` workspaces for parallel agent execution.
  * Agent review panels and explicit workspace control hand-off (`request` / `release`).
  * Local LLM inference via embedded `vllm.cpp` for zero-latency inline completion, code generation, and codebase Q&A backed by GraphRAG.
  * Ambient static analysis headers displaying per-file and repo-wide cyclomatic complexity, rolling-window code duplication, and call stack depth.

---

## Keybindings

Spectre uses a deterministic modal and sequential leader-key design where **`Shift` reverses the directional vector** of motions and operators.

### Modes & Global
| Key | Action |
| :--- | :--- |
| `i` / `a` | Enter Insert mode before / after cursor |
| `I` / `A` | Enter Insert mode at start of line / on new line |
| `v` / `V` | Toggle Visual character / line mode |
| `o` | Swap visual selection anchor |
| `b` | Multi-cursor selection mode |
| `Esc` | Return to Normal mode / Close active menu |
| `Space + ; + n` | New file |
| `Space + ; + r` / `R` | Request / Release control of workspace |
| `Space + ; + q` | Quit Spectre |

### Navigation
| Key | Action |
| :--- | :--- |
| `h` `j` `k` `l` | Move cursor left, down, up, right |
| `w` / `W` | Jump to word start (forward / backward) |
| `e` / `E` | Jump to word end (forward / backward) |
| `0` / `$` | Jump to start / end of current line |
| `%` | Jump to matching start or end of code block |
| `Space + g` / `G` | Jump to top / bottom of file |
| `f` / `F` + `<char>` | Find character on current line (forward / backward) |
| `t` / `T` | Toggle tag / Untag current line |
| `[slot] + t` | Jump directly to numbered tag slot |

### Modifications, Multi-Cursor & History
| Key | Action |
| :--- | :--- |
| `Shift + h` `j` `k` `l` | Add cursor left, down, up, right |
| `g` | Add or remove cursor at position |
| `x` / `X` | Delete character at / behind cursor |
| `d + <motion>` | Delete range |
| `c` / `C + <motion>` | Replace range (forward / backward) |
| `.` / `# + .` | Repeat last action / Execute numbered macro |
| `[#] + Shift + .` | Start / stop macro recording |
| `u` / `U` | Undo / Redo last command |

### Search, Replace & Menus
| Key | Action |
| :--- | :--- |
| `Space + s + f` / `b` | Fuzzy find file / open buffer |
| `Space + s + c` / `a` | Search content across project files / open buffers |
| `Space + s + s` or `/` | Search within active buffer |
| `Space + r + c` / `a` / `s` | Replace across project files / open buffers / active buffer |
| `Space + t` / `.` | Open tag / macro selection menu |
| `Space + u` | Open branching undo/redo history menu |
| `Space + h` / `H` | Show declaration or implementation / error or warning |

### Windows, Workspaces & Agents
| Key | Action |
| :--- | :--- |
| `Space + w + v` / `h` | Split window vertically / horizontally |
| `Space + w + c` / `b` | Close active window / active buffer |
| `Space + w + n` / `N` | Create / delete workspace |
| `Space + w + r` | Rename current workspace |
| `Ctrl + h` `j` `k` `l` | Focus window left, down, up, right |
| `m + a` / `c` / `g` / `t` | Ask / Code completion / Spawn / Terminate agent |
| `m + y` / `n` | Confirm / Deny agent request |
| `m + r` | Open review panel for all agent workspaces |

---

## Requirements

* **OS:** Linux or Windows
* **Terminal:** Any terminal emulator supporting the [Kitty keyboard protocol](https://sw.kovidgoyal.net/kitty/keyboard-protocol/) (e.g., Kitty, Ghostty, WezTerm, Foot, Alacritty).
* **Alternative Terminals:** Windows Powershell and Command Prompt also tested and compatible.

### Executables

We have cross-compiled for Linux and Windows for x86 as a convenience and included in the repo (also for convenience vs. best practice).

Linux (x86): `spectre`
Windows: `spectre.txt`

For Windows, the easiest way to run is to do the following:
- Clone the repo or download `spectre.txt` specifically.
- Navigate to downloads location in Windows Powershell.
- Run: `cp spectre.txt spectre.exe`

This bypasses Windows check of the file due to being downloaded from the Internet and not being signed with a certificate bought from Microsoft. You are free to build from source. However, we recognize many corporate Windows laptops have strict restrictions and limited access to required dependencies. 

---

## Governance & Contributions

Spectre is open-source software built around a strict, opinionated core. To preserve its zero-configuration philosophy and minimal footprint:
* Pull requests that introduce configuration files, plugin APIs, or alternative keymap modes will not be accepted.
* Contributions that improve Tree-sitter grammar edge cases, UTF-8/grapheme rendering, platform support, additional languages, performance, or explicitly listed roadmap features are welcome.

## OS Support

All development for Rogue LLC (eg. RogueDB and Spectre) is on Arch Linux. We do not test compatibility for other popular distributions such as Ubuntu, Debian, Fedora, Kali, etc.

We have no plans to purchase a license from Microsoft to sign the executable, host on their App store, or otherwise invest into the Microsoft ecosystem. All support will be solely for compatibility, not performance or any Windows quirks.

Apple is not supported because we do not use or own Apple products for testing. 

## License

Use the code how you see fit, but we encourage contributions back to Spectre vs. forks. This ultimately reduces duplicated work across the space of text editors. If you do use Spectre, you do so at your own risk. 

There are ~24k lines of core code at the time of writing, so it is small enough to do your own due diligence if you feel it necessary. All dependencies are listed in MODULE.bazel and are primarily tree-sitter language parsers.
