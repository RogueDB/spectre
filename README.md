# Spectre

A zero-configuration C++ terminal code editor (TUI) with all the features required for modern workflows:
- Embedded LSP: code syntax highlighting, auto-complete, definition/implementation lookup
- Flexible Editing: multi-cursor support, macros, and undo/redo history tree
- Visual Management: isolated workspaces, tile window management, and tags
- Static Code Analysis: code complexity, duplication, function call depth
- Technical Debt: directed diamonds, duplicate calls, linear chains, and pass-through functions
- Local AI [future]: embedded llm.cpp and direct integration in workflow 
- Misc.: code formatting, terminal support, user defined commands for AI

---

## Why?

If you are coming from Vim, Neovim, Helix, Zed, or Emacs, these are all great text editors. Vim motions and keyboard driven development are vastly superior than GUIs. Our argument for TUI users is that all of the above should be the default and packaged as a single binary.

If you are coming from Visual Studio, VSCode, Eclispe, Cursor, or any other GUI, Spectre streamlines the keyboard shortcuts and motions into a single, unified approach. An engineer can comfortably pick up the majority of commands within an hour. Within 1-2 days, you should be comfortable with most commands. In a week, muscle memory should have most engineers navigating and editing code faster than with a GUI.

At a high level, choosing Spectre means an editor that prioritizes simplicity, speed, and developer efficiency out of the box. Choosing Spectre is choosing responsiveness, minimal runtime footprint, and minimal load on compute resources. We are continuously looking for ways to reduce memory footprint, RAM utilization, CPU utilization, and latency.

---

## Architecture

All features are fully embedded. This means no external servers of any kind: LSP, AI model serving, terminal emulators, etc. We intentionally reduced external dependencies to a handful of core components: tree-sitter parsers, utf8 library, and Rust regex and ignore crates.

Tree-sitter provides the heavy lifting for AST across code. We support several languages: C, C++, C#, Go, Java, JavaScript, Java, Markdown, Proto, Python, Rust, and Typescript. More languages can be easily added if a tree-sitter parser is available. All of the code indexing for auto-completion, definition/implementation lookup, and static analysis are derived from the AST. By doing this, LSPs are eliminated with far faster performance, a fraction of the compute, and a fraction of the memory footprint.

Workspaces are all designed with isolation in mind. Everything is separated such that AI agents can run independently, or you may have multiple active workflows (ex. long running tests + feature development + CI/CD pipelines) in progress. Both scenarios are equally supported so that you don't need separate windows and terminals to switch between repos and agents.

Future: Access to the terminal will be through Spectre managed backend processes and piping. This eliminates the need for additional emulator dependencies and all of the complexity involved. In addition, all of the commands that work in Spectre normally will work in the terminal buffers.

Future: Embedding llm.cpp directly into the binary. By doing this, the serialization and deserialization overhead, dual context footprints, and network latency are eliminated. Direct integration allows injection of AST and buffer context directly into model context. AI agents get assigned isolated jj workspaces with the ability to seamlessly request and relinquish control when manual intervention is necessary. Direct access with dedicated keybindings means direct integration into your workflow (eg. the buffers) without extra menus, CLI commands, or script calls.

---

## Performance

The result of a TUI designed from the ground-up to support all of these features is a minimal footprint. Even before compute and RAM became so expensive, the philosophy behind RogueDB and now Spectre has always been to maximize utilization of the provided hardware.

| Component | Neovim + `clangd` | Spectre |
| :--- | :--- | :--- |
| **Editor Base RSS** | 110 MB | **65 MB** *(includes live repo index & compressed undo DAG)* |
| **Code Intelligence Overhead** | 589 MB (`clangd`) | **222 KB** *(in-process Tree-sitter AST & symbol index)* |
| **Total Resident Memory** | **~699 MB** | **67 MB (10.4x reduction)** |

Latency tends to stay under 16ms for all keystrokes, menus, auto-complete, and searches. This has held true 150k line repos with dozens of buffers open while maintaining under 150MB of RAM.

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

### 4. High-Throughput Multi-Cursor Engine
- **Linear Scaling Across Thousands of Lines:** Batch mutations operate over sorted byte offsets within the UTF-8 gap buffer, supporting simultaneous edits across thousands of cursors without frame drops or input latency.
- **Granular Cursor & Clipboard Control:** Supports arbitrary cursor placement and deselection (`b`, `g`, `H`/`J`/`K`/`L`), dynamically switching between a shared global clipboard and isolated per-cursor clipboards based on selection state.

### 5. Compressed Undo DAG & Jujutsu (`jj`) Persistence
- **Branching Transaction History (`Space + u`):** Edits are recorded in a memory-compressed Directed Acyclic Graph (DAG) supporting state rewind, isolated replay, transaction splitting, 3-way branch merging, inline diff inspection (`v`), and history filtering (`/`).
- **Version Control Lifecycle:** Buffers auto-save directly against Jujutsu (`jj`) working-copy commits. Intra-commit edits remain navigable within the in-memory Undo DAG until finalized into immutable `jj` commit history.

### 6. Integrated Search, Replace, Tags & Macros
- **Repository & Buffer Search:** Built-in fuzzy file/buffer discovery (`Space + s + f`/`b`) paired with high-speed content search and batch replacement across repository files, open buffers, or the active buffer (`Space + s`/`r`).
- **Positional Tags & Command Macros:** Line-level bookmark slots with direct numeric jumps (`t`, `[#] + t`) and deterministic command macro recording (`[#] + Shift + .`), both accessible through filterable selection menus (`Space + t`/`.`).
- **Window Management:** Native vertical and horizontal viewport splitting (`Space + w + v`/`h`) with directional focus navigation (`Ctrl + h`/`j`/`k`/`l`).

---

## Disclaimer

This is the TUI that we use for coding. Bugs, quality of life, workflow inefficiencies, performance issues, and critical features impact us equally with efforts to quickly shore those. 

We do not claim to have written the fastest possible implementation to provide the absolute lowest latency possible. The architecture, design, and techniques were largely dictated with extensive code generation and manual review. A usable TUI to replace Neovim's deficiencies in a short timeframe meant offloading much of the manual writing process. Part of Spectre's purpose was to understand the limits with only moderate intervention. 

As time allows, the code is being systematically re-evaluated manually to strip away unnecessary complexity, duplicate work, technical debt, etc. to further shrink the memory footprint, reduce compute burden, and further improve latency on even larger codebases and more active buffers.

---

## Planned Capabilities (Active Development)

- **Multi-Workspace Concurrency:** Isolated Spectre workspaces (`Space + w + n`/`N`/`r`) mapped to distinct Jujutsu (`jj`) workspaces with explicit lease hand-offs (`Space + ; + r`/`R`), enabling conflict-free parallel execution across repositories and agents.
- **Embedded Local Inference (`llm.cpp`):** In-binary LLM execution (`m + a`/`c`/`g`/`t`) with direct buffer and AST GraphRAG access—eliminating network serialization latency, external API costs, and third-party data exposure, paired with a dedicated agent workspace review panel (`m + r`).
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
    # + Space + w         Jump to workspace #
    Space + w + w         Toggle last active workspace
    Space + w + [|]       Previous|next workspace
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

### Operating System Support
- **Linux:** All internal development at Rogue LLC (RogueDB and Spectre) runs on **Arch Linux**. Other distributions (Ubuntu, Debian, Fedora, etc.) are not formally tested.
- **Windows:** Maintained strictly for functional compatibility. Rogue LLC has no plans to purchase Microsoft code-signing certificates, distribute through the Microsoft Store, or optimize around Windows-specific platform quirks.
- **macOS:** Unsupported. We do not own Apple hardware to even do tests on.

---

## Governance & License

Spectre is maintained as an opinionated, zero-configuration TUI.

- **Automatic Rejection:** Pull requests introducing configuration files, plugin/scripting APIs, or alternative keybinding schemas will not be merged.
- **Appreciated Contributions:** Bug fixes across Tree-sitter parsers, UTF-8/grapheme rendering improvements, additional language grammars, performance optimizations, and items aligned with the active roadmap.

Use the codebase as you see fit, at your own risk. Upstream contributions are encouraged over forks to avoid duplicating engineering effort across the editor space. With ~30,000 lines of core C++ (including tests), the codebase remains small enough for independent source auditing, with all external dependencies (primarily tree-sitter grammars) explicitly declared in `MODULE.bazel`.
