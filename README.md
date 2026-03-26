# SP-Assign

System Programming Assignments

## Repository Structure

Each assignment lives in its own dedicated folder:

```
SP-Assign/
├── hw1/    # Assignment 1
├── hw2/    # Assignment 2
└── ...
```

## Branch Strategy

Assignments are managed via branches:

| Branch | Description |
|--------|-------------|
| `main` | Stable, finalized assignments |
| `hwN`  | Work-in-progress branch for assignment N |

Create a new branch for each assignment:

```bash
git checkout -b hw3
mkdir hw3
# ... add your files ...
git add hw3/
git commit -m "hw3: initial commit"
git push origin hw3
```

## Building (C Assignments)

```bash
cd hwN
gcc *.c -o main
```
