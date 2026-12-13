# cobc370

A COBOL-74 compiler for MVS 3.8j that runs on MVS 3.8j. It reads COBOL and
emits S/370 assembler, which the system's own IFOX00 assembles and IEWL links.
The compiler is a load module on the guest, so a TK4- or TK5 system compiles,
links and runs COBOL with no host in the loop. The same source also builds as a
host cross-compiler. The generated module is self-contained: the runtime it
needs is emitted into it, and `SYS1.COBLIB` is never referenced.

The reason it exists is VSAM. **IBM's ANS COBOL, the compiler MVS 3.8j actually
ships, cannot open a VSAM file at all** -- a program on that system reaches VSAM
only through a hand-written assembler shim. `cobc370` supports all three
organizations natively, and every VSAM test in this repository is checked
against such a shim to prove it behaves the same.

It targets COBOL-74 -- ANSI X3.23-1974, the standard of the machine's own era --
plus the IBM spellings the programs of that era used, and it stops there.
COBOL-85 constructs are refused, on purpose. It is not a general-purpose COBOL
compiler and does not try to be.

## State

Feature work closed on 2026-08-29; the Report Writer was completed on the
30th. Against the twelve modules of the 1974 standard, checked element by
element against the standard's own lists:

| module | level |
|---|---|
| Nucleus, Table Handling, Sequential I-O | **Level 2, complete** |
| Relative I-O, Inter-Program Communication, Library | **Level 2, complete** |
| Indexed I-O | **Level 2, complete** (alternate keys read under `OPEN INPUT`; see below) |
| Segmentation | **Level 2, complete** |
| Report Writer | **Level 1, complete** (its only level) |
| Sort-Merge | `SORT`, `RELEASE`, `RETURN` through the system sort, as IKFCBL00 does it; `MERGE` by the compiler itself, since the system sort merges only from JCL; not `COLLATING SEQUENCE` |
| Debug, Communication | not implemented -- each has a null level, which conforms |

`docs/COBOL74-CONFORMANCE.md` is the element-by-element map;
`docs/COBOL74-ROADMAP.md` is the plan that closed it and what was left out, and
why.

`docs/manual` is the *COBC370 Language Reference*, a draft being written
a chapter at a time: what the compiler accepts and where it parts from
IKFCBL00, with every example compiled by `make -C src test` and the ones
that show their output run on MVS. `make -C src manual` builds it as HTML
and PDF.

Verified by compiling a real production workload: a corpus of 30 programs,
all of which compile, and whose **monthly general-ledger batch -- 37 steps, 18
of them COBOL -- prints every one of its 1,631 figures identical to the output
of IBM's own compiler.** Load modules are smaller -- about half the size in
aggregate on the measurement in `docs/MEASUREMENTS.md`, a third on the later
full build -- and, after the optimization pass, the CPU time of the COBOL steps
is at IBM's (0.6s either way, at the noise floor of the step accounting).

181 regression tests, all green, every one diffed against an oracle -- and
for the Report Writer the oracle is the 1974 text itself, hand-derived from
its presentation-rule tables, with IBM's own compiler run on the same
source wherever its 1968-vintage Report Writer reaches.

| area | supported |
|---|---|
| data | `DISPLAY`, `COMP` (to 9 digits), `COMP-3`, `INDEX`; edited pictures; `REDEFINES`, `RENAMES`, `OCCURS` to three levels with `INDEXED BY`, `KEY`, and `DEPENDING ON`; `SIGN`, `SYNCHRONIZED`, `JUSTIFIED`, `BLANK WHEN ZERO`; levels 01-49, 66, 77, 88; `OF`/`IN` qualification; `CURRENCY SIGN`, `DECIMAL-POINT IS COMMA`; up to 18 digits |
| verbs | `MOVE` (with `CORRESPONDING`), `ADD SUBTRACT MULTIPLY DIVIDE COMPUTE` with `GIVING`, `ROUNDED`, `REMAINDER`, `ON SIZE ERROR`, `**`; `IF` with class, sign, condition-name and abbreviated conditions; `PERFORM` (`TIMES`, `UNTIL`, `VARYING ... AFTER ... AFTER`, `THRU`); `GO TO` (`DEPENDING ON`, `ALTER`); `SEARCH` and `SEARCH ALL`; `SET`; `STRING`, `UNSTRING`, `INSPECT`, and IBM's `EXAMINE` with `TALLY`, `TRANSFORM`, `EXHIBIT`, `ON`, `READY`/`RESET TRACE` and `NOTE`; `SORT` with `RELEASE` and `RETURN`; `DISPLAY`/`ACCEPT` with `UPON`/`FROM` and `DATE`/`DAY`/`TIME`; `CALL literal` and `CALL identifier` with `USING`, `CANCEL`, `EXIT PROGRAM`, `GOBACK`; `COPY ... REPLACING` (host side, `-I`) |
| QSAM | sequential read, write, rewrite; fixed and variable-length records (`RECORDING MODE`, `RECORD CONTAINS m TO n`), blocked and unblocked, `BLOCK CONTAINS 0`; `OPTIONAL`, `EXTEND`, `WRITE ... ADVANCING` exactly as IBM's compiler writes it (the record's first byte, machine carriage control), `LINAGE` with `END-OF-PAGE`, `USE` declaratives |
| ISAM | QISAM load and sequential read, BISAM random read |
| **VSAM KSDS** | read, load, update in place, read/write/delete by key, `START`, `ACCESS IS DYNAMIC` (with `OPEN I-O` too); `ALTERNATE RECORD KEY ... WITH DUPLICATES` on VSAM alternate indexes and paths -- `READ`/`START ... KEY IS` an alternate, the key of reference for `READ NEXT`, statuses `02`/`22`/`23` |
| **VSAM ESDS** | read, load, update in place, extend |
| **VSAM RRDS** | read, load, read/write/delete by record number, `START` |
| reports | Report Writer entire: `RD` with `CONTROL`, `PAGE` and `CODE`; all seven group `TYPE`s; `LINE` (absolute, `PLUS`, `NEXT PAGE`), `NEXT GROUP`, `COLUMN`, `SOURCE`, `VALUE`, `SUM ... UPON ... RESET`, `GROUP INDICATE`, `JUSTIFIED`, `BLANK WHEN ZERO`; `LINE-COUNTER`/`PAGE-COUNTER`; `INITIATE`, `GENERATE` (detail or summary), `TERMINATE`, `USE BEFORE REPORTING`, `SUPPRESS`; presented by the standard's tables, not an approximation of them |

Beyond the compiler TK5 ships. IBM's ANS COBOL on this system (IKFCBL00)
is a 1968-standard compiler; each of these was measured against it:

- `FILE STATUS`, on QSAM files as on VSAM, ISAM and relative files. IKFCBL00
  refuses the clause (IKF1017I-E).
- Large items. A PICTURE repetition count may have more than five digits
  and an `OCCURS` may pass 32,768; IKFCBL00 cuts both (IKF2021I-C,
  IKF1140I-E). WORKING-STORAGE is limited by the region, not by the
  compiler: Harry E ran a one-million-byte item and a `PIC X(10) OCCURS
  100000` table on TK5. (The constants region -- literals, file control
  blocks, work areas -- is a separate 8K, or 12K when WORKING-STORAGE fits
  in 4K, and the compiler says so if a program outgrows it.)
- VSAM KSDS, ESDS and RRDS natively, which IKFCBL00 cannot do at all.
- The 1974 standard's `INSPECT`, `MERGE`, `LINAGE` and `SIGN` clause, which
  IKFCBL00 does not have, beside IBM's own `EXAMINE`, `TRANSFORM`,
  `EXHIBIT`, `ON` and `TRACE`.
- Every error in a compile reported in one listing.

What is deliberately not there, each refused with a message that says so:

- Reading by an `ALTERNATE RECORD KEY` in a program that opens the file
  `I-O`. This VSAM will not have a base cluster and its paths open together
  while the base is open for output, so updates go by the prime key (VSAM
  maintains the alternate indexes) and alternate-key reads need `OPEN
  INPUT` -- two opens, or two programs. The roadmap records the probes.
- `COMP` past nine digits -- doubleword binary on a machine with no 64-bit
  arithmetic. Everything else computes in packed decimal to 18 digits.
- `COLLATING SEQUENCE` on SORT and MERGE; Debug, Communication; and every
  COBOL-85 spelling.

## Why not just...

Each of these is real, and each was looked at before this compiler was
written or while it was checked.

- **...call VSAMIO?** Jay Moseley's assembler routine works. It is how an
  IKFCBL00 program reaches VSAM. The program fills in a parameter block,
  CALLs the routine and checks a return code itself. Here VSAM is a
  `SELECT`, an `FD` and `READ`/`WRITE`/`START`/`REWRITE`/`DELETE`, with
  `FILE STATUS`, alternate keys, and ESDS and RRDS as well as KSDS. VSAMIO
  was the reference: Jay's own test programs, rewritten for native VSAM,
  produce byte-identical output (`docs/VSAM-PLAN.md`).
- **...use `AMP=AMORG`?** The ISAM interface lets an ISAM program run
  against a KSDS. The program is still an ISAM program: one key, so no
  alternate indexes; KSDS only; a load in ascending key order; and no
  `FILE STATUS`, which IKFCBL00 refuses on every file. Its source is
  IBM's ISAM dialect (`NOMINAL KEY`, `DA-I-` names), not the
  `ORGANIZATION IS INDEXED`/`RECORD KEY` form later compilers use for
  VSAM. cobc370 also compiles that ISAM dialect natively, checked against
  IKFCBL00.
- **...use a later IBM compiler?** VS COBOL II and its successors are
  licensed IBM products. They cannot be distributed with the public-domain
  MVS 3.8j that TK4- and TK5 are built on.
- **...use GnuCOBOL?** It is a host compiler for COBOL-85 and later, not a
  compiler for MVS 3.8j. It serves here as a second oracle where a
  construct is portable, and the 1974 standard decides where the two
  disagree (`docs/COBOL74-ROADMAP.md`).
- **...support COBOL-85?** That is not this compiler's purpose. It matches
  the system's own era. COBOL-85's new reserved words break 1974
  programs, and 24-bit addressing makes code size matter.

## When a program checks

A program that hits bad packed data abends S0C7 and says nothing about where.
That is true of IBM's ANS COBOL too -- measured, not assumed. This one says:

    COBC370: PROGRAM CHECK 0C7 LINE 00012 OFFSET 0003F8

A label per statement and a table pairing them with source lines let a SPIE exit
turn the interrupt address into a line number. It costs about four bytes per
statement plus a 250-byte exit, armed once per load module, and the message goes
to the job log beside the `IEF472I` that reports the abend. The completion code
becomes U3007 -- 3000 plus the interruption code -- and `docs/MEASUREMENTS.md`
explains why it is not S0C7 and what was tried.

`cobc370 -s program.cbl` removes all of it.

## Building

Each dated release carries host binaries for Linux, macOS and Windows,
built and checked by CI on their own platforms, and the MVS package:
COBC370.xmit, COBC370.aws and cobc370-mvs.zip, whose SHA256s are in the
release notes and reproduce from `make -C src mvs`. The Linux and Windows
ones are static. The macOS one is unsigned: if it came through a browser,
`xattr -d com.apple.quarantine cobc370` lets it run. To build from source:

    cd src && make cobc370

No dependencies beyond a C compiler. Ragel is needed only to regenerate
`picture_scan.c` from `picture.rl`; the generated file is committed.

## Compiling a program

    src/cobc370 program.cbl -o program.asm
    src/cobc370 program.cbl -o program.asm -I copybooks

The output assembles with `ASMFCLG` on the guest. `COPY` members are found on
the `-I` directories or beside the program, under the name as written or in
lower case, with or without a `.cpy`, `.cob`, `.cbl` or `.txt` suffix; nothing
but the copied text reaches the guest.

For a build tool, `-MMD` writes a make rule naming the source and every
copybook the compile opened, as GCC does: `-MF` names the file (the default is
the output with `.d`), `-MT` the target, and `-MP` adds an empty rule per
copybook so that deleting one does not break the build.

    src/cobc370 program.cbl -o program.asm -I copybooks -MMD -MP

The exit status is IKFCBL00's return code, the worst severity reported: 0
clean, 4 warnings, 8 cautions (a doubtful entry the compiler made something
of; the assembler is still written), 12 errors (nothing written), 16 no
compile at all (a table of the compiler's own full, a file not to be had).

## Running on MVS 3.8j

The compiler itself is a load module, `COBC370`, built on the host with
[cc370](https://github.com/mvslovers/cc370) (GCC 3.4.6 for i370) against
[libc370](https://github.com/mvslovers/libc370) and delivered as an XMIT
and as a standard-label tape image for Hercules, `COBC370.aws`, which one
IEBCOPY job restores. `docs/INSTALL-MVS.txt` covers installing it either way,
and `make -C src mvs` builds both, reproducibly. On the guest it
reads SYSIN, writes the assembler to SYSPUNCH and runs in `REGION=8192K`.

`jcl/COBCCLG.jcl` is the closed loop -- COBC370, IFOX00, IEWL, GO -- with the
COBOL source and its copybooks in one PDS:

    //RUN  EXEC COBCCLG,MEM=HELLO

Every test program compiles on the guest to assembler byte-identical to the
host build's (126 of 126). `docs/PORT-PLAN.md` is the record of the port: the
memory diet that fit the compiler in an 8MB region, the EBCDIC work, and the
toolchain route.

## Running the tests

The tests compile on the host and then *run on a real MVS 3.8j guest*, because
the whole point is what the machine does with the code. This repository knows
nothing about how to start one. It delegates:

    export COBC370_RUNNER=/path/to/your-runner
    bin/cobc-regress

`COBC370_RUNNER` names a program taking two arguments -- a JCL deck and a file
to write the printed output to. It defaults to `tk5-run`, if one is on PATH.
Generated job cards carry `USER=HERC01,PASSWORD=@HERC01PW@`; substituting that
token is the runner's business, which is why no credential and no path to one
appears anywhere in this repository.

Individual tests: `bin/cobc-regress arith redef`. The sweep also runs the
static-call, dynamic-call and ISAM round trips in `bin/`.

## How correctness is established

Not by inspection. Every test is diffed against an oracle produced by an
independent implementation:

- **Non-VSAM tests** are checked against IBM's ANS COBOL compiling the same
  source, or against GnuCOBOL where the construct is portable.
- **VSAM tests** are checked against Jay Moseley's VSAMIO, an assembler engine
  that drives VSAM directly. ANS COBOL has no VSAM, so there is no other
  reference. For every test that changes a cluster the contents are read back
  and compared as well -- messages matching is not enough when the point is
  what got written.

  One test has no VSAMIO counterpart, and the README says so rather than
  implying otherwise: VSAMIO cannot express `ACCESS IS DYNAMIC` in the sense
  COBOL means it. That one is checked against cluster contents already verified
  against VSAMIO. `docs/VSAM-PLAN.md`, slice 10.

The oracle is not the authority; the 1974 text is. Four times the two
disagreed, the standard was read, and the compiler followed it against
GnuCOBOL: the reset order of `PERFORM VARYING ... AFTER`, `SEARCH VARYING` an
integer item, the receiving side of `OCCURS DEPENDING ON`, and `DISPLAY` of an
implied decimal point.

`docs/DIFFERENTIAL-TESTING.md` explains why this matters: six real bugs came out
of running against production data and JCL that the unit tests could not have
found, including a COMP alignment error that silently selected zero of 24,525
transactions and still returned RC=0000.

## Performance

`bench/run.sh` runs nine constructs a million times each under both compilers
and reads CPU seconds from the step accounting. After the optimization pass
every primitive is at or ahead of IBM's: packed add and compare level,
`COMP` add 0.02s against 0.03s, `COMPUTE` 0.39s against 0.53s, a `CALL` 0.09s
against 0.17s, an unsigned zoned compare five times faster. The table, and
what each change was, are under Optimization in `docs/COBOL74-ROADMAP.md`.

## Layout

    src/     the compiler: one C file, plus a Ragel scanner for PICTURE
    tests/   131 COBOL programs and their oracles
    bin/     the regression harness, the three round-trip checks, and
             cobc-ccvs to run the NIST CCVS-85 corpus through the front end
    bench/   the micro-benchmarks
    jcl/     COBCCLG, the compile-assemble-link-go proc for the guest
    docs/    COBOL74-CONFORMANCE.md -- where this compiler sits against the
             twelve modules of ANSI X3.23-1974; COBOL74-ROADMAP.md -- the plan
             that closed the language, and the optimization record; the
             development log, differential-testing notes, measurements, VSAM
             and ISAM design notes

## License

MIT. See `LICENSE`.

The test fixtures under `tests/data/` are action cards from Jay Moseley's VSAMIO
test suite, included so the tests stand alone; that package is his work and is
not redistributed here.

## Credits

Jay Moseley's VSAMIO package is the reference implementation the VSAM support is
verified against, and reading it answered questions no manual did: MODCB
flipping OPTCD to NUP around an insert and back, ARG pointing into the record
area at the key offset rather than at a field of its own, and ARG being set for
every non-ESDS request whether or not the program uses it -- which is why an
RRDS load does not abend on its first WRITE. The test fixtures under
`tests/data/` are action cards from his test suite; the package itself is not
redistributed here. He was told what his work is holding up here, offered the
removal of even those cards, and was glad to see it in use.

The TK5 distribution by Rob Prins, and TK4- by Juergen Winkelmann and TK3 by
Volker Bandke before it, are what make running MVS 3.8j practical at all.
