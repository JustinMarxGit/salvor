# The TestDisk fork

Salvor builds TestDisk's and PhotoRec's core from a fork,
[JustinMarxGit/testdisk](https://github.com/JustinMarxGit/testdisk), branch `salvor-hooks`,
pinned as the submodule `third_party/testdisk`. The branch is upstream's master plus the
patches below. Each one is written so it can be offered upstream: TestDisk's own programs
behave exactly as before unless a front end turns the new code on.

| Patch | What it adds | Offered upstream |
|---|---|---|
| ui_hooks | Questions, progress, Stop and messages for front ends other than ncurses | Not yet |
| log_set_handler | Every log line to a front end, without a log file or the stderr redirect | Not yet |

More patches come with the milestones that need them: output paths chosen by the caller,
partition search without the text interface, and fixes found on the way.

## ui_hooks

Built without ncurses, TestDisk drops the questions it asks before a write (the write goes
ahead), shows no progress and can't be stopped. `src/ui_hooks.h` gives each of those places
a call that a front end can answer:

| Call | Without hooks |
|---|---|
| `ui_ask(site, answer_without_ui, format, ...)` | Asks through ncurses when built with it, otherwise returns `answer_without_ui`: the answer the code used to assume |
| `ui_progress(site, done, total)` | Nothing |
| `ui_stop_requested(site)` | 0 |
| `ui_message(site, text)` | Nothing (`display_message` has already logged the text) |

`site` names the place, e.g. `dimage.append`. salvor-engine installs its hooks with
`ui_hooks_set()` (`engine/src/hooks.c`).

Converting a site, from `dimage.c`:

```c
/* before */
#ifdef HAVE_NCURSES
    if(stat_buf.st_size > 0)
      res=ask_confirmation("Append to existing file ? (Y/N)");
#endif

/* after */
    if(stat_buf.st_size > 0)
      res=ui_ask("dimage.append", 1, "Append to existing file ? (Y/N)");
```

Where ncurses draws inline (a progress bar, a key check), the ncurses code stays and the
hooks go in an `#else` branch beside it.

**The audit.** [`ui-sites.yaml`](ui-sites.yaml) lists every call into the ncurses
interface in the files salvor-engine builds (`sites`), and every hook call by site name
(`hooks`). `tools/check_feature_map.py` fails when:

- a site is missing from the list, or the list names one the code no longer has;
- a site is marked `hooked` but its function has no matching hook call;
- a site is `waived` without a reason;
- the `hooks` list doesn't match the code, or two hook calls share a site name;
- `display_message` stops handing its text to `ui_message`.

After converting sites, run `python3 -I tools/check_feature_map.py --update-ui-sites`, then
set each remaining site's status by hand.

## log_set_handler

`log_open()` points stderr at TestDisk's log file. salvor-engine instead calls
`log_set_handler()`: it receives every log line even with no log file open, and sends them
to the app as `log` events ([protocol](protocol.md#events)).

## Keeping up with upstream

```sh
cd third_party/testdisk
git fetch https://github.com/cgsecurity/testdisk.git master
git rebase FETCH_HEAD
cd ../..
python3 -I tools/check_feature_map.py
```

Then build and test as usual, push the branch to the fork, and commit the new submodule
commit in Salvor.
