# How craft works

A tour of the code, in the order the data flows. Each part names the file to read next.

## Objects: content decides the name

[`object.c`](../src/object.c) stores four kinds of object: file contents (blob), folders (tree), commits and tags. The name of an object is the SHA-1 of its kind, size and content. Three things follow:

- The same content is only ever stored once.
- Damage is always noticed, because the content no longer matches its name. Every read checks this.
- A commit's name covers its files, its parents and so all of its history.

New objects are written under temporary names and flushed to disk together, then renamed into place. Nothing may point at an object before that flush, so `index_save` and `ref_write` both call `odb_flush` first.

An object can claim to be any size. `loose_parse` compares the claim with what zlib could possibly produce from the bytes on disk before it allocates memory.

## The index: fast answers to "what changed?"

[`index.c`](../src/index.c) lists every tracked file with its object name, size and timestamps. If a file's size and times match the list, `status` does not open it.

There is a trap here, which Git calls [the racy index problem](https://git-scm.com/docs/racy-git). If you edit a file in the same instant the index is saved, and its size stays the same, the timestamps look clean forever. craft reads the content of any file whose time is not older than the index. When it saves the index again, it stores size 0 for such files, so the next command looks again too.

## Packs: many objects in one file

[`pack.c`](../src/pack.c) reads and writes Git's pack format, where most objects are stored as differences from a similar one.

**Writing** (`craft gc` and `craft push`). Objects are sorted so similar ones sit together: by kind, then file name, then size. Each is compared with the ten before it, across several threads. [`delta.c`](../src/delta.c) does the comparing. It indexes the old version in 16-byte blocks, slides a rolling hash over the new version, and extends each match in both directions.

**Reading** (`craft clone` and `craft fetch`). A received pack has no list of object names, so craft works them out. It first finds where each object starts, then solves all the deltas in parallel, starting from the objects that are stored whole.

`gc` writes the new pack, flushes it, and only then removes the old copies. It removes an old pack only if every object in it is in the new one.

## Diff: the shortest edit

[`diff.c`](../src/diff.c) is Myers' algorithm in linear space. It searches from both ends of the files at once and splits the problem where the two searches meet, so it never stores its history. Lines that are missing from the other file are set aside first, because they must be changes. Two files with little in common would take very long, so the search stops at a cost limit and settles for a good split.

Many diffs are equally short. craft picks the same one as Git: slide a changed block next to a change in the other file if it can reach one, otherwise as far down as it goes. This is not only about looks, because it decides whether two edits touch in a merge.

## Merge: two sets of changes

[`merge.c`](../src/merge.c) compares each side with their common ancestor. Changes in different places are both kept. Changes that overlap or touch are a conflict, unless both sides did the same thing.

**Finding the ancestor.** A best common ancestor is a shared commit that is not the parent of another shared commit. craft marks what each side can reach and applies that rule directly, so it does not depend on commit dates being right.

**Several ancestors.** If two branches have merged each other before, there may be more than one best ancestor. craft merges those first and uses the result as the base, as Git does.

**Files against folders.** One side can turn `notes` into a folder while the other edits the file `notes`. craft keeps both and moves the file to `notes~HEAD`. That name must be free on both sides. An early version checked only one, and random testing caught it losing a file.

## Moving a branch

[`refs.c`](../src/refs.c) moves a branch by writing `main.lock`, flushing it and renaming it over `main`. Creating the lock fails if it exists, so two commands cannot both hold it.

A lock alone is not enough. Two commits can start from the same parent, and the second would silently drop the first. So a branch only moves if it still points at the commit the command started from. Otherwise the command stops and says to try again. A test runs six writers at once and checks that every commit reported as done is in the history.

## Files on disk

[`worktree.c`](../src/worktree.c) switches between snapshots. It checks every file first and refuses if any uncommitted work would be lost, before it changes anything.

A repository is untrusted input. A hostile one may contain a file called `.git/hooks/post-checkout`, or a link called `a` that points outside plus a file called `a/x`. `path_safe` rejects names that any common file system would treat as `.git`, and craft never writes through a link.

## Talking to a server

[`remote.c`](../src/remote.c) speaks Git's smart HTTP protocol through libcurl. To fetch, it lists the server's branches, says which commits it wants and has, and streams the pack to disk. It then indexes the pack and walks from every new branch tip to check that nothing is missing. Only after that do the branches move.

`CRAFT_TOKEN` is sent only over HTTPS or to your own machine, and only to the host in the address you gave. If the server redirects to another host, no request there carries it.

A clone runs in a second process. If it fails or is stopped, the first one removes what it made, so the same command can be run again.

## How it is tested

Real Git is the judge. Each test in [`tests/`](../tests) builds its own repository.

| Test | What it checks |
|---|---|
| `test_same.py` | Runs the same random commands in Git and craft. Commit ids, index and status must match after every step |
| `test_text.py` | Diffs must apply with `git apply` and be as short as Git's minimal mode. Merges and `.gitignore` rules must give Git's result |
| `test_net.py` | Clone, fetch, pull and push against Git's own server, then against servers that cut off, corrupt or lie |
| `test_safety.py` | Stops craft at every write step of six commands. Also flips bits, unpacks bombs and checks out hostile repositories |
| `test_cli.py` | Mistakes, uncommitted work, odd states and many commands at once |
| `fuzz.c` | Feeds damaged data to every parser, and checks that deltas, diffs and merges rebuild their input |

Two details about the comparison. By default, Git's merges also follow renamed files and use a different diff method. The tests turn both off, because craft does neither.

Stopping craft at a write step simulates a crash or a kill, not a power cut. The order of flushes is designed for power cuts too, but no test here pulls the plug.
