## Project: QUASH — A Simple UNIX-like Shell (C)

### Repository
This repository contains the source code and report for a simple shell named `quash`, implemented in C using UNIX process primitives. Submit the GitHub URL for grading: `https://github.com/asarekwaku/operatig-system-proj1.git`.

### Build and Run
1. Build
   - `make`
   - Output binary: `./quash`
2. Clean
   - `make clean`

### Usage
- Start the shell: `./quash`
- Type commands as you would in a typical POSIX shell. Examples:
  - `ls -l`
  - `echo hello world`
  - `cat testDir1/file1.txt`
  - Builtins such as `cd` and `exit` are handled internally.

---

## Report (2+ pages)

### 1. Objective
The objective of this assignment is to understand the workings of a command-line interface (CLI) and obtain a working knowledge of process forking and signaling. The deliverable is a functional minimal shell that can parse commands, execute external programs via `fork()` and `exec*()`, manage built-in commands within the parent process, and handle signals in a user-friendly manner.

### 2. Background and Design Overview
A UNIX shell provides an interactive loop that repeatedly reads a command line, interprets it, and either executes a built-in routine or spawns a child process to run an external program. The core design is structured around the classical Read–Eval–Print Loop (REPL):

1. Prompt the user and read input (Read)
2. Parse the input into a command and arguments (Eval: parse phase)
3. Dispatch to either built-in handlers or to a child process via `fork()`/`execve()` (Eval: execution phase)
4. Print results or errors and repeat (Print)

This project focuses on correctness, robustness, and clarity rather than implementing the full POSIX feature set. We target the common user flows that demonstrate process creation, waiting, and basic signal behavior.

### 3. Features Implemented
- Command prompt and input handling using standard I/O
- Tokenization of command lines into `argv`-style arrays
- Execution of external programs using `fork()` and `execvp()`
- Synchronous waiting on foreground jobs using `waitpid()`
- Support for built-in commands implemented in-process (parent):
  - `cd [dir]` — change the current working directory (defaults to `$HOME`)
  - `exit`/`quit` — terminate the shell
  - `pwd` — print the current working directory
- Basic environment variable expansion for `$HOME` in `cd` (where applicable)
- Minimal signal handling for `SIGINT` (Ctrl-C) so that user interrupts terminate the foreground child without killing the shell itself

Note: The current implementation prioritizes stability of the core primitives above, and is designed to be a foundation for extensions like I/O redirection, pipelines, and background jobs.

### 4. Process Creation and Execution Flow
When the user enters a non-builtin command, the shell performs:

1. `fork()` to create a child process.
2. In the child:
   - Reset default signal dispositions as necessary for correct child behavior.
   - Execute the command with `execvp(cmd, argv)`.
   - If `execvp` fails (e.g., command not found), print an informative error and `exit(127)`.
3. In the parent:
   - Block until the child finishes using `waitpid(child_pid, &status, 0)` for foreground execution.
   - Decode the exit status using `WIFEXITED/WEXITSTATUS` and `WIFSIGNALED/WTERMSIG` and present useful diagnostics.

This model ensures the shell remains responsive and consistent, while foreground processes consume terminal control until they exit.

### 5. Parsing and Error Handling
Input parsing is deliberately conservative. The shell splits input on whitespace, ignoring empty commands. Error cases addressed include:

- Empty input lines: ignored and the prompt is re-displayed
- Unknown/bad commands: errors surfaced from `execvp` in child
- `cd` edge cases: nonexistent directories or permission issues are reported with `perror`
- Truncation and line-length constraints: input is bounded to prevent buffer overflow

The intent is to emphasize predictable behavior and clear user feedback.

### 6. Signal Handling Strategy
The shell installs a `SIGINT` handler in the parent process to prevent Ctrl-C from terminating the shell itself. Foreground child processes inherit default behavior, meaning a user interrupt typically terminates the child as expected. After the child exits, the shell continues its REPL. This separation mirrors typical UNIX shell behavior and illustrates the role of signal disposition across fork/exec boundaries.

### 7. Built-in Commands
Built-ins are executed within the shell process (no `fork()`):

- `cd [dir]`
  - Without arguments: change to `$HOME` if available
  - With a path: attempt `chdir(path)` and report errors
- `pwd`
  - Uses `getcwd()` to print the absolute working directory
- `exit` or `quit`
  - Cleanly terminates the shell loop and returns control to the caller (the OS)

Placing these in the parent is necessary, since changing directories or exiting must affect the shell process itself rather than a transient child.

### 8. Testing Strategy
Testing included manual and scripted checks:

- Build verification with `make` on macOS and Linux toolchains
- Command execution: `ls`, `echo`, `cat`, `wc`, and argument/flag combinations
- Error propagation: invalid commands, permission errors, and non-existent files
- Built-in correctness: `cd` into valid and invalid directories, `pwd` path output
- Signal handling: run long-lived processes (e.g., `sleep 10`) and interrupt with Ctrl-C

Artifacts in `testDir1/` and `testDir2/` provide simple I/O fixtures to validate behavior.

### 9. Limitations and Future Work
This shell intentionally omits several advanced features:

- Pipes (`|`) and I/O redirection (`>`, `>>`, `<`)
- Background jobs (`cmd &`) and job control (`fg`, `bg`, `jobs`)
- Command substitution, quoting rules, and variable expansion beyond trivial cases
- Configuration files (`.rc`) and advanced prompts

Future improvements could layer these capabilities incrementally:

1. Implement redirection by manipulating file descriptors in the child before `execvp`
2. Add simple pipelines by creating multiple children and connecting via `pipe()`
3. Introduce background execution with `waitpid(..., WNOHANG)` and a jobs table
4. Improve parsing with a tokenizer that understands quotes and escapes
5. Expand the set of built-ins (e.g., `export`, `which`, `help`)

### 10. How to Run for Grading
1. Clone the repository
2. Build with `make`
3. Run `./quash`
4. Validate built-ins (`cd`, `pwd`, `exit`), external commands, and Ctrl-C behavior

### 11. Development Environment
- Language: C (C99)
- Compiler flags: `-Wall -Wextra -std=c99`
- OS tested: macOS (Darwin) and Linux

### 12. Acknowledgments
This project is a course assignment to strengthen understanding of UNIX processes, `fork/exec`, and signals via a practical shell implementation. The structure mirrors the minimal functionality of standard shells to focus learning on the core primitives.

---

If you encounter any issues building or running `quash`, please open an issue or contact the maintainer.