# Spectre

An architectural overview of Spectre, a zero-configuration C++ terminal code editor unifying AST-driven code intelligence, static analysis, multi-cursor editing, and branching history within a single native process.

---

## Overview

Modern development environments force a structural trade-off between host resource efficiency and out-of-the-box capability. Lightweight terminal editors minimize baseline memory but require extensive configuration and external language server processes to function as complete IDEs. Conversely, full-featured GUI and Electron editors provide integrated workflows at the cost of multi-gigabyte memory footprints, IPC serialization overhead, and background daemon sprawl.

Spectre eliminates both configuration maintenance and external process dependencies. Compiled as a self-contained C++ binary, Spectre executes syntax parsing, symbol indexing, auto-formatting, hierarchical static analysis, and multi-cursor editing directly against an in-memory UTF-8 gap buffer—establishing a complete development baseline using less than 100MB on Spectre's own codebase.

TODO: [INSERT_VIDEO - Uncut terminal recording launching Spectre on a C++ repository, executing fuzzy file navigation, applying a 1,000-line multi-cursor edit, inspecting hierarchical static analysis metrics, and rewinding state via the branching history graph]

---

## Architectural Comparison

Existing editors cluster into four architectural models, each introducing distinct operational bottlenecks:

- **Extensible Terminal Editors (Vim, Neovim, Emacs):** Minimal core binaries that rely on embedded scripting runtimes (LuaJIT, Vimscript, Elisp), third-party plugin ecosystems, and external LSP servers. Achieving full IDE parity requires ongoing configuration maintenance and incurs heavy external language server memory overhead.
- **Pre-Configured Terminal Editors (Helix):** Removes configuration scripting and integrates native Tree-sitter + multi-cursor editing, but delegates symbol resolution, diagnostics, and formatting to external LSP processes (`clangd`, `gopls`, `tsserver`), leaving memory consumption and daemon management unchanged.
- **GUI & AI-First Editors (VS Code, Cursor, Zed):** Prioritize immediate usability through integrated UIs and extension marketplaces, introducing substantial Chromium/GPU memory footprints, IPC serialization latency across extension hosts, or recurring cloud subscription dependencies.
- **Monolithic IDEs (Visual Studio, Eclipse):** Provide deep static analysis and refactoring engines tightly coupled to heavyweight runtimes (.NET, JVM), resulting in multi-gigabyte baseline RAM usage, slow cold-start initialization, and OS/GUI lock-in.

| Tooling / Feature | **Spectre** | **Vim / Neovim / Emacs** | **Helix** | **Zed / VS Code / Cursor** | **Visual Studio / Eclipse** |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Configuration Overhead** | **None** (deterministic binary) | High (Lua / Vimscript / Elisp) | Low + external LSP setup | Moderate (JSON, extensions) | Moderate (project/GUI profiles) |
| **Symbol & AST Engine (70k C++ repo)** | **Sub-second** | Minutes | Minutes | Minutes | Minutes |
| **Memory Profile (Spectre Repo)** | **67 MB total** | ~700 MB (with `clangd`) | ~630 MB (with `clangd`) | Not Benchmarked | Not Benchmarked |
| **Multi-Cursor Execution** | **Native (1,000s of lines, zero lag)** | Plugin-emulated (degrades at high line counts) | Native | Native (degrades at high line counts) | Native (limited ergonomics) |
| **Undo / State Model** | **Compressed branching DAG + diff** | Undo tree (no native merge/split) | Basic undo tree | Linear per-file stack | Linear per-file stack |
| **Static Code Analysis** | **In-process (Repo to Function)** | External CLI / CI linters | External CLI linters | Extension-dependent | Built-in (high CPU/RAM cost) |
| **Version Control Model** | **Native Jujutsu (`jj`) integration** | Plugin wrappers (`fugitive`, `magit`) | Git diff gutter only | Git UI / worktree extensions | Integrated Git / TFVC |

---

## Memory Profile

To quantify the impact of eliminating scripting VMs and external LSP daemons, memory utilization was measured while indexing Spectre's own 1.6 MB C++ repository:

| Component | Neovim + `clangd` | Spectre |
| :--- | :--- | :--- |
| **Editor Base RSS** | 110 MB | **65 MB** *(includes live repo index & compressed undo DAG)* |
| **Code Intelligence Overhead** | 589 MB (`clangd`) | **222 KB** *(in-process Tree-sitter AST & symbol index)* |
| **Total Resident Memory** | **~699 MB** | **67 MB (10.4x reduction)** |

By sharing a unified UTF-8 buffer representation across the editor, syntax parser, symbol indexer, and static analyzer, Spectre avoids inter-process JSON-RPC serialization and duplicate AST allocations entirely. Additionally, all AST features are driven through tree-sitter to reduce total external dependencies.

TODO: [INSERT_IMAGE - Process memory comparison (`htop` / `/proc/smaps_rollup`) showing Spectre at 67 MB total RSS next to Neovim + clangd at 699 MB RSS on the same 1.6 MB C++ codebase]

---

## Core Subsystems

### 1. Deterministic Modal Interface
- **Zero Configuration:** Spectre ships with a fixed, standardized command grammar. No configuration files, startup scripts, or plugin hooks are parsed at runtime.
- **Symmetric Key Topology:** Commands execute through modal operators and sequential `Space`-prefixed leader menus. Across navigation and mutation primitives, `Shift` inverts directional execution (`w`/`W` next/previous word, `f`/`F` forward/backward character search, `u`/`U` undo/redo, `p`/`P` paste after/before).

### 2. In-Process Code Intelligence & Auto-Formatting
- **11 Supported Languages:** Native Tree-sitter integration for **C, C++, C#, Java, JavaScript, TypeScript, Python, Rust, Go, Protobuf, and Markdown**.
- **Repository-Wide Resolution:** Declaration/implementation lookups (`Space + h`), diagnostics (`Space + H`), and context-aware autocompletion resolve directly against local file ASTs and project dependency graphs without spawning external language servers.
- **AST-Driven Formatting (Future):** Code auto-formatting executes directly over Spectre's internal syntax trees without invoking external formatting binaries.

### 3. Zero-Latency Hierarchical Static Analysis
Spectre reuses its cached tree-sitter index to compute structural code metrics continuously across **Repository, Folder, File, and Function** scopes (`Space + ; + a`) with impercetible traversal latency:
- **Extended Cyclomatic Complexity:** Quantifies control-flow branching density to isolate high-complexity functions and subsystems.
- **AST Rolling-Window Duplication:** Hashes normalized syntax subtrees to identify duplicated logic across files regardless of formatting or identifier changes.
- **Maximum Function Call Depth:** Evaluates repository-wide call graphs to measure worst-case execution depth and coupling.

TODO: [INSERT_IMAGE - Spectre Static Code Analysis panel (`Space + ; + a`) displaying simultaneous Repository, Folder, File, and Function metrics alongside active source code]

### 4. High-Throughput Multi-Cursor Engine
- **Linear Scaling Across Thousands of Lines:** Batch mutations operate over sorted byte offsets within the UTF-8 gap buffer, supporting simultaneous edits across thousands of cursors without frame drops or input latency.
- **Granular Cursor & Clipboard Control:** Supports arbitrary cursor placement and deselection (`b`, `g`, `H`/`J`/`K`/`L`), dynamically switching between a shared global clipboard and isolated per-cursor clipboards based on selection state.

TODO: [INSERT_VIDEO - Simultaneous multi-cursor refactoring across 2,000+ lines demonstrating cursor deselection, per-cursor yank/paste, and immediate viewport rendering]

### 5. Compressed Undo DAG & Jujutsu (`jj`) Persistence
- **Branching Transaction History (`Space + u`):** Edits are recorded in a memory-compressed Directed Acyclic Graph (DAG) supporting state rewind, isolated replay, transaction splitting, 3-way branch merging, inline diff inspection (`v`), and history filtering (`/`).
- **Version Control Lifecycle:** Buffers auto-save directly against Jujutsu (`jj`) working-copy commits. Intra-commit edits remain navigable within the in-memory Undo DAG until finalized into immutable `jj` commit history.

TODO: [INSERT_IMAGE - Interactive History Graph menu (`Space + u`) illustrating divergent edit branches and an inline diff preview (`v`)]

### 6. Integrated Search, Replace, Tags & Macros
- **Repository & Buffer Search:** Built-in fuzzy file/buffer discovery (`Space + s + f`/`b`) paired with high-speed content search and batch replacement across repository files, open buffers, or the active buffer (`Space + s`/`r`).
- **Positional Tags & Command Macros:** Line-level bookmark slots with direct numeric jumps (`t`, `[#] + t`) and deterministic command macro recording (`[#] + Shift + .`), both accessible through filterable selection menus (`Space + t`/`.`).
- **Window Management:** Native vertical and horizontal viewport splitting (`Space + w + v`/`h`) with directional focus navigation (`Ctrl + h`/`j`/`k`/`l`).

---

## Planned Capabilities (Active Development)

- **Multi-Workspace Concurrency:** Isolated Spectre workspaces (`Space + w + n`/`N`/`r`) mapped to distinct Jujutsu (`jj`) workspaces with explicit lease hand-offs (`Space + ; + r`/`R`), enabling conflict-free parallel execution across repositories and agents.
- **Embedded Local Inference (`vllm.cpp`):** In-binary LLM execution (`m + a`/`c`/`g`/`t`) with direct buffer and AST GraphRAG access—eliminating network serialization latency, external API costs, and third-party data exposure, paired with a dedicated agent workspace review panel (`m + r`).
- **Opt-In RogueDB Integration:** Optional gRPC/Protobuf connectivity to RogueDB instances for cross-repository GraphRAG indexing, persistent multi-session undo history, and live schema introspection.
- **Auto-Formatting:"" No external dependency formatter with reasonable defaults for consistent styling.

---

## Command Reference

```text
  [MODES]
    i|a, I|A              Insert (before|after, line start|new line below)
    v|V, o                Visual char|line (toggle), swap anchor
    b                     Multi-cursor mode
    Esc                   Normal mode / close menu / clear extra cursors

  [GLOBAL]
    Space + ; + q         Quit
    Space + ; + n         New file
    Space + ; + a         Static code analysis
    Space + ; + r|R       Request|release workspace lease

  [SEARCH & REPLACE]
    Space + s + f|b       Find file|buffer
    Space + s + a|c       Search in files|buffers
    Space + s + s, /      Search active buffer
    Space + r + a|c|s     Replace in files|buffers|active buffer

  [MENUS]
    Space + t|.           Select tag|macro
    Space + u             History graph (Enter: rewind, /: filter, v: diff)
    Space + h|H           Symbol lookup|diagnostics
    Menu keys             j|k: move, /|i: filter, Enter: accept/expand

  [WINDOW & WORKSPACE]
    Space + w + v|h       Split window vertically|horizontally
    Space + w + c|b       Close active window|buffer
    Space + w + n|N       Create|delete workspace
    Space + w + r         Rename current workspace
    Ctrl + h|j|k|l        Focus window left|down|up|right

  [NAVIGATION]
    h|j|k|l               Move left|down|up|right
    w|W, e|E              Word start|end (next|previous)
    0|$                   Start|end of line
    %                     Matching block boundary
    Space + g|G           Top|bottom of file
    f|F + <char>          Find char on line (forward|backward)
    t, T, [#] + t         Toggle tag, untag line, jump to tag slot

  [EDITING & MACROS]
    H|J|K|L, g            Add cursor (L|D|U|R), toggle/cycle cursor
    x|X, dd, d + <mot>    Delete char (at|behind), line, motion
    yy, y + <mot>, p|P    Yank line, motion, paste after|before
    c|C + <mot>           Change motion (forward|backward)
    u|U                   Undo|redo
    ., [#] + Shift + .    Repeat last action, toggle macro recording

  [AGENTS]
    m + a|c|g|t           Ask|complete|spawn|terminate agent
    m + y|n               Confirm|deny request
    m + r                 Agent review panel
```

---

## Deployment & Platform Support

### Runtime Requirements
- **Operating Systems:** Linux (x86_64) and Windows (x86_64).
- **Terminals:** Full support for terminals implementing the [Kitty keyboard protocol](https://sw.kovidgoyal.net/kitty/keyboard-protocol/) (Kitty, Ghostty, WezTerm, Foot, Alacritty). Tested and compatible with **Windows PowerShell** and **Command Prompt**.

### Pre-Compiled Binaries
Cross-compiled x86_64 executables are committed directly to the repository to simplify deployment on restricted corporate environments without local build toolchains:

- **Linux:** `./spectre`
- **Windows:** Distributed as `spectre.txt` to bypass Windows SmartScreen execution blocks on unsigned internet downloads. To execute via PowerShell:
  ```powershell
  cp spectre.txt spectre.exe
  .\spectre.exe
  ```

### Operating System Policy
- **Linux:** All internal development at Rogue LLC (RogueDB and Spectre) runs on **Arch Linux**. Other distributions (Ubuntu, Debian, Fedora, etc.) are not formally tested.
- **Windows:** Maintained strictly for functional compatibility. Rogue LLC has no plans to purchase Microsoft code-signing certificates, distribute through the Microsoft Store, or optimize around Windows-specific platform quirks.
- **macOS:** Unsupported. We do not own or maintain Apple hardware for testing.

---

## Governance & License

Spectre is maintained as an opinionated, zero-configuration system. To preserve architectural focus and prevent scope creep:

- **Out of Scope:** Pull requests introducing configuration files, plugin/scripting APIs, or alternative keybinding schemas will not be merged.
- **Accepted Contributions:** Bug fixes across Tree-sitter parsers, UTF-8/grapheme rendering improvements, additional language grammars, performance optimizations, and items aligned with the active roadmap.

Use the codebase as you see fit, at your own risk. Upstream contributions are encouraged over forks to avoid duplicating engineering effort across the editor space. With ~30,000 lines of core C++ (including tests), the codebase remains small enough for independent source auditing, with all external dependencies (primarily tree-sitter grammars) explicitly declared in `MODULE.bazel`.
