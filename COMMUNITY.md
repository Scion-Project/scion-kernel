# Community

HakiOS is built by whoever turns up and does the work: people who own a phone and a debugger, people who read
Apple's open source, people who write drivers, tests and documents. This file says how to take part, and keeps the
code and the money apart.

## Taking part

- **You need nothing but a patch.** No account with anybody, no membership. Open an issue, send a pull
  request, or put a result in `docs/` ([CONTRIBUTING.md](CONTRIBUTING.md)).
- **What a contribution is licensed under** is what the file it touches is under: the kernel patch and the files
  that sit in Apple's tree under APSL 2.0, everything else MIT ([LEGAL.md](LEGAL.md), [NOTICE](NOTICE)).
- **A contribution brings nothing of Apple's or a vendor's.** No Darwin file, no firmware, no key, no screenshot of
  either. CI runs `tools/provenance-check.py` and fails a change that does. If you are not sure what counts, ask first.
- **Results are reported as seen.** A test says what ran, on which phone, with which arguments, and what did not.
  "Does not work" and "I did not try" are both useful, and are not the same.

## Ways to help that need no phone

The open configuration (`make qemu-open`) boots in QEMU with nothing of Apple's and nothing of any phone's. Most of
the project is reachable from there: the loader, the configuration tools ([configs.md](docs/configs.md)), the boot
argument catalogue ([boot-args.md](docs/boot-args.md)), the driver reviews ([driver-review/](docs/driver-review)), the
translations, and a port to another SoC starting from its device tree ([devices/](devices)).

## Conduct

Be exact, be kind about people and hard on claims. No harassment; no doxxing; no pressure to run something
you do not understand. Maintainers may remove what breaks this, and say why.

## Reporting

A security problem, or a file that infringes somebody's rights: open an issue marked as such, or write to the
maintainers listed in the repository, and it will be looked at and, where warranted, removed.
