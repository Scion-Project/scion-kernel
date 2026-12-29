# Contributing

Anyone can contribute. You don't need a phone, an invitation or write access, and a first pull request can be one line.

## Your first change

1. **Pick something.** A [good first issue](https://github.com/Scion-Project/scion-kernel/issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22)
   needs no phone. Or fix what annoyed you: a wrong sentence in the documentation counts.
2. **Fork, make a branch, change it.** For anything large, ask first in an issue or in
   [Discussions](https://github.com/Scion-Project/scion-kernel/discussions), so that nobody does the same work twice.
3. **Run what fits your change** (below) and open a pull request against `main`. A draft is fine if you want early comments.
4. **We review it.** If something has to change, we say what. When it is approved, comment `/merge` and it goes in under your name
   ([how that works](#merging-your-own-pull-request)).

Using an AI tool is fine. You answer for the change: read it, and say in the pull request what you tested and what you did not.

## What to run

| You changed | Run |
|---|---|
| documentation | `python3 tools/docs-check.py` |
| a driver or a header | `python3 tools/arch-check.py`, `python3 tools/extern-check.py`, and the driver's own test in `tools/` if it has one |
| a boot argument | `python3 tools/boot-args.py --check` |
| the loader or the kernel | `make doctor`, then `make qemu-open`: it boots in QEMU with nothing of Apple's |

If you can't run one, open the pull request anyway and say so. The full checks run on our side.

## Ways to help

- **No phone:** documentation, translations (`README.zh.md`, `README.uk.md`), host tests, splitting large files, QEMU.
- **A Galaxy S9, S9+ or Note9:** send a [tester report](https://github.com/Scion-Project/scion-kernel/issues/new?template=tester-report.yml), even when everything worked.
- **Another phone:** [Port a device](docs/porting/index.md) starts from its device tree.

## The two rules that get a change refused

- **Nothing of Apple's or a phone maker's in the tree**: no firmware, no system files, no screenshots of iOS.
- **Say what you saw.** "Not tried on a phone" is a good answer; claiming a test that was not run is not.

## Conventions

You don't have to know all of these for a small change; a reviewer will point out what matters.

- One phone, one directory: anything that only one device needs goes to `devices/<name>/`; the
  kernel, loader and user space stay device-neutral and take their numbers from the device tree
  and the phone's own Android.
- Nothing of Apple's in the tree: no Darwin files, images, caches, screenshots or headers derived
  from the firmware. The build takes what it needs from the IPSW the user got
  themselves (`sysimage/unpack.sh`, `xnuloader/mkidentity.sh`); no script downloads Apple's files. CI refuses pictures and Darwin files.
- Nothing of the vendor's either: firmware is pulled from the user's phone (`make firmware`).
- Kernel changes are commits in the fork [Scion-Project/xnu](https://github.com/Scion-Project/xnu) (`docs/xnu-fork.md`); a pull request
  here then moves the profile's `fork_commit` (CI checks that the pinned commits can be fetched).
- Say in the commit message what the phone did, not only what the code does: a run's log line
  is worth more than an adjective.
- Names: files are `hakios.<thing>.c`, identifiers `hakios_<thing>`, sysctls `kern.hakios.*`,
  devices `/dev/hakios-<thing>`.
- Licenses: the kernel patch and files are APSL 2.0 (derived from XNU); everything else is MIT, but for
  a patch to third-party code, which keeps that code's license (`THIRD_PARTY_LICENSES.md`).
  Third-party code goes into `NOTICE`.
- Kernel code: [docs/architecture.md](docs/architecture.md) is the design a change is reviewed against (layers, one
  responsibility per file, codecs with host tests, steps as tables) and ends with how to add a driver. No file of
  `drivers/` or `socs/` passes 800 lines unless `tools/arch-size.allow` lists it (`python3 tools/arch-check.py`); a file
  that has to grow past that is split first, in a pull request that moves code and changes nothing else.

## Legal and licensing

- HakiOS is an independent research project and is not affiliated with Apple. See `LEGAL.md`.
- The kernel patch and files are APSL 2.0 (derived from XNU); everything else is MIT, but for a
  patch to third-party code, which keeps that code's license. Do not relabel XNU-derived code as MIT. New third-party code goes into `NOTICE` and
  `THIRD_PARTY_LICENSES.md` with its origin and license.
- Nothing of Apple's in the tree: no Darwin files, images, caches, screenshots or headers derived
  from the firmware. Nothing of the vendor's firmware either. If you add a file whose origin or
  license you are not certain of, mark it "to verify" in `THIRD_PARTY_LICENSES.md` rather than
  asserting it is cleared.
- You can build and test the whole open path with nothing of Apple's:

  ```sh
  make qemu-open      # kernel + placeholder loader + the hello RAM disk, under QEMU
  ```

  The full Darwin user space (`make qemu`, `make phone`) additionally needs software and firmware you
  supply yourself.

## CI

`.github/workflows/check.yml` lists the checks. They run on our own machines (`scion-ci`), not on GitHub's, so a pull request from a
fork shows no checks at first: they start once an owner has read and approved the change. See [docs/CI.md](docs/CI.md).

## Merging your own pull request

You do not need write access. Once an owner of the organisation has approved your pull request, comment `/merge` on it, that word
alone. It is squashed into `main` with you as its author when:

- the approval is for your newest commit (a push after it needs a new approval) and no owner's request for changes is open;
- it is not a draft and does not conflict with `main`;
- `scion-ci/check-linux` has passed. It does not start by itself for a fork: the approval starts it, or an owner does.

You can comment before all that is true: the bot answers with what is missing and merges when it is settled. The program is
`ci/scion-ci/merge_approved.py`; it looks every two minutes.

## The regression gate (maintainers)

You do not need to run this for your pull request.

CI checks the tree; it does not check the phone. A change that touches what runs on the S9 is merged
only after a full run of the regression gate on a phone for the merged state (the merge train's
tree): `gate/gate.sh`, then `gate/merge-ok.sh <PR>` must say MERGE-OK. A PASS is promoted to the
stable channel, the image any phone can go back to. See [gate/README.md](gate/README.md).
