# SP-Assign

System Programming (CSE344, GTU) homework assignments and final project, all written in C for Linux.

| Folder | Topic |
|--------|-------|
| `hw1/` | File search utility |
| `hw2/` | Multi-process file search with a custom regex engine (`regexPlus`) |
| `hw3/` | Elevator simulation with shared memory and a coordinator process |
| `hw4/` | Multi-process pipeline (reader, parser, dispatcher, analyzer, aggregator, watchdog) with shared-memory IPC |
| `hw5/` | Multithreaded courier/order system with a priority queue and SIGINT handling |
| `hw6/` | Networked "Hogwarts" server with wizard and professor clients |
| `final_project/` | Stock trading system: server (`ServerTrd`), `ticker`, `trader`, `analyst` |

Each folder has its own `Makefile` and, where available, a PDF report (`report.pdf`).

## Building

```bash
cd hwN          # or final_project
make
make clean
```

Requires `gcc` and `make` on Linux (POSIX threads, shared memory and sockets are used).

## Notes

Compiled binaries, archives and editable report sources are not tracked (see `.gitignore`).
Published for reference; if you are a student, please write your own solutions.
