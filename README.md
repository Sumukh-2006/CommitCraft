<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/banner-dark.svg">
  <img src="docs/assets/banner-light.svg" width="100%" alt="CommitCraft: a working Git, written in C.">
</picture>

<br><br>

[![CI](https://github.com/Sumukh-2006/CommitCraft/actions/workflows/ci.yml/badge.svg)](https://github.com/Sumukh-2006/CommitCraft/actions/workflows/ci.yml)
<img src="https://img.shields.io/badge/C-A8B9CC?style=flat-square&logo=c&logoColor=white" alt="C">
<img src="https://img.shields.io/badge/Linux%20and%20macOS-444c56?style=flat-square" alt="Linux and macOS">
<img src="https://img.shields.io/badge/Git%20compatible-3b82f6?style=flat-square&logo=git&logoColor=white" alt="Git compatible">

**[Try it in your browser](https://commitcraft-git.vercel.app/)**

</div>

CommitCraft is a version control system that reads and writes real Git repositories. Clone from GitHub with `craft`, commit, merge and push, and Git can pick up where you left off. It is about 6,700 lines of C and uses only OpenSSL, zlib and libcurl.

## Watch it

https://github.com/user-attachments/assets/ac309fe2-ae5b-47ed-880a-26f3828a7f1d

## Try it in your browser

<a href="https://commitcraft-git.vercel.app/"><img src="docs/assets/site.webp" width="100%" alt="The CommitCraft website: a box to make a commit, beside a commit history drawn in dots"></a>

[**commitcraft-git.vercel.app**](https://commitcraft-git.vercel.app/) runs the real C program, compiled to WebAssembly. Nothing to install.

- Type Git commands in a terminal and watch the commit tree grow
- Pull the plug at any of 24 moments in a commit, and see what is left on the disk
- Settle a merge conflict, then download the repository and open it with Git

There is a guided tour if you would rather be shown. A web page cannot talk to a Git server, so clone, fetch, pull and push need the installed version.

## See it work

This is a real session on this repository. Git reads the result without knowing craft was involved.

<img src="docs/assets/terminal.svg" width="100%" alt="Terminal: craft clones from GitHub, makes two branches, merges them, draws the history, and git shows the same commits">

## What it can do

<table>
  <tr>
    <td width="33%" valign="top"><h3>Talks to GitHub</h3>Clone, fetch, pull and push over HTTPS, using Git's own protocol.</td>
    <td width="33%" valign="top"><h3>Merges branches</h3>Three-way merges with the same conflicts as Git, even when branches have merged each other before.</td>
    <td width="33%" valign="top"><h3>Packs tightly</h3>Stores similar files as differences. Redis' 110,000 objects fit in 105 MB.</td>
  </tr>
  <tr>
    <td valign="top"><h3>Survives crashes</h3>Stopped at any write step, the repository is still whole.</td>
    <td valign="top"><h3>Protects your work</h3>Switching and merging refuse to overwrite changes you have not committed.</td>
    <td valign="top"><h3>Distrusts input</h3>A hostile repository cannot plant a hook or write outside its folder.</td>
  </tr>
</table>

## Install it

You need a C compiler, OpenSSL, zlib and libcurl.

```bash
sudo apt install -y build-essential pkg-config libssl-dev zlib1g-dev libcurl4-openssl-dev   # Ubuntu
brew install openssl@3 curl pkg-config                                                      # macOS

git clone https://github.com/Sumukh-2006/CommitCraft.git
cd CommitCraft && make && sudo make install

craft clone https://github.com/jqlang/jq
cd jq && craft log --graph --oneline
```

| | Commands |
|---|---|
| **Start** | `init` `clone` |
| **Change** | `add` `rm` `restore` `commit` `reset` |
| **Look** | `status` `diff` `log` `show` `reflog` |
| **Branch** | `branch` `switch` `merge` `cherry-pick` `tag` |
| **Share** | `remote` `fetch` `pull` `push` |
| **Look after** | `gc` `fsck` |
| **Inside** | `cat-file` `ls-tree` `hash-object` `rev-parse` `merge-base` |

To push, put a GitHub access token in `CRAFT_TOKEN`. craft reads your name and email from Git's settings.

## How it works

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/flow-dark.svg">
  <img src="docs/assets/flow-light.svg" width="100%" alt="Your files go to the index, then the object store, then packs, then a server">
</picture>

[**The design document**](docs/DESIGN.md) explains each part and the problems it had to solve.

| File | Job |
|---|---|
| [`object.c`](src/object.c) | Names content by its hash, and stores and checks it |
| [`pack.c`](src/pack.c) [`delta.c`](src/delta.c) | Packs many objects into one file, using several threads |
| [`index.c`](src/index.c) [`worktree.c`](src/worktree.c) | Staging, status, `.gitignore` and switching |
| [`diff.c`](src/diff.c) [`merge.c`](src/merge.c) | Shortest diffs and three-way merges |
| [`commit.c`](src/commit.c) [`refs.c`](src/refs.c) | History, common ancestors, and moving branches safely |
| [`remote.c`](src/remote.c) | Git's protocol over HTTP |
| [`web/`](web) | The website. `sh web/build.sh` builds it with Emscripten |

## Checked against Git

Git is the judge: both programs do the same work, then the tests compare what they stored.

| Check | Result |
|---|---|
| 37,440 random edits and commands in both | Same commit ids, index and status after every one |
| 8,800 random files merged in both | Same bytes, conflict markers included |
| Stopped at each of 109 write steps | Repository whole every time |
| 21 hostile repositories, 14 kinds of broken server | All refused |
| The browser build against the normal one | Same output and files in 137 checks |
| 5.4 million damaged inputs from a fuzzer | No crashes, no invalid memory access |

The random tests take a seed, and the counts above are from 40 seeds. Run them with `make test` and `make fuzz`. CI runs them on Linux and macOS. `node tests/web.mjs` checks the browser build.

## Speed

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/speed-dark.svg">
  <img src="docs/assets/speed-light.svg" width="100%" alt="On the Redis repository: clone takes craft 2.7 s and Git 4.9 s, status 14 and 15 ms, log 120 and 74 ms, repacking 7.7 and 6.2 s">
</picture>

Measured on the Redis repository with native Git 2.50 on an Apple M5, using [`tests/bench.py`](tests/bench.py). craft's pack is 18% larger than Git's (105 MB against 89 MB). One reason clone is faster is that craft does less: Git also checks each object for SHA-1 collision attacks.

## What it doesn't do

- SSH addresses, shallow clones, submodule contents, LFS and line-ending conversion
- Follow renamed files in diffs and merges
- SHA-256 repositories. craft refuses these and other formats it does not know, instead of guessing

## Who built it

[**Sumukh Shandilya**](https://github.com/Sumukh-2006). It grew out of a [university assignment](docs/COURSE_BRIEF.md) on file systems at PES University.
