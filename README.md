<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/banner-dark.svg">
  <img src="docs/assets/banner-light.svg" width="100%" alt="CommitCraft: Git’s core ideas, rebuilt in C.">
</picture>

<br><br>

<img src="https://img.shields.io/badge/C-A8B9CC?style=flat-square&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/OpenSSL-721412?style=flat-square&logo=openssl&logoColor=white" alt="OpenSSL">
<img src="https://img.shields.io/badge/SHA--256-3b82f6?style=flat-square" alt="SHA-256">
<img src="https://img.shields.io/badge/Make-444c56?style=flat-square&logo=gnu&logoColor=white" alt="Make">

</div>

## Watch it in under a minute

https://github.com/user-attachments/assets/d066fbe8-0591-407c-bb4a-ba48e73fd999

## What it does

CommitCraft is a small version control system that works the way Git does inside. It saves snapshots of your files, avoids storing the same content twice and keeps a linked history of commits.

<table>
  <tr>
    <td width="33%" valign="top"><h3>Names files by content</h3>Each object is stored under its SHA-256 hash, so copies are free and damage is detectable.</td>
    <td width="33%" valign="top"><h3>Snapshots folders</h3>Nested folders become tree objects, like in Git.</td>
    <td width="33%" valign="top"><h3>Survives crashes</h3>Files are written to a temporary name first, then swapped in.</td>
  </tr>
</table>

## Try it

You need a C compiler and the OpenSSL headers. On Ubuntu:

```bash
sudo apt install -y build-essential libssl-dev
git clone https://github.com/Sumukh-2006/CommitCraft.git
cd CommitCraft && make

export PES_AUTHOR="Your Name <you@example.com>"
./pes init
./pes add hello.txt
./pes commit -m "First snapshot"
./pes log
```

| Command | What it does |
|---|---|
| `pes init` | Start a repository |
| `pes add <file>` | Stage a file |
| `pes status` | Show what's staged or changed |
| `pes commit -m "..."` | Save a snapshot |
| `pes log` | Show the history |

To run the checks, use `make all && ./test_objects && ./test_tree && bash test_sequence.sh`.

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/flow-dark.svg">
  <img src="docs/assets/flow-light.svg" width="100%" alt="Files to staging area to object store to history">
</picture>

| File | Job |
|---|---|
| [`object.c`](object.c) | Stores and verifies content |
| [`tree.c`](tree.c) | Turns folders into tree objects |
| [`index.c`](index.c) | Manages the staging area |
| [`commit.c`](commit.c) | Creates commits and walks history |

## Who built it

[**Sumukh Shandilya**](https://github.com/Sumukh-2006). The command line, headers and tests came from a university starter kit. I wrote the object store, trees, staging area and commit creation. The original assignment is in the [course brief](docs/COURSE_BRIEF.md).
