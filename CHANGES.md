# Changes

One entry per package of the MVS load module, newest first. A package is
named by its date and what it brought; the SHA256 is of `COBC370.xmit`,
and `docs/INSTALL-MVS.txt` in the package describes that build. Each entry
names the cobc370 commit it was built from, so `git log` between two
entries has the detail. Tests: how many compile on the guest byte-identical
to the host compiler, which is what the port sweep checks.

## 2026-12-28, second package (`v2026.12.28-comp`) -- a wrong store to a subscripted COMP item

`5dcebe6`, SHA256 `0f6644cfd8177dc2…`, 770,640 bytes, 255 tests.
COBC370.aws SHA256 `47b1944e8c278e57…`, 770,269 bytes.

Take this one in place of the other 2026-12-28 package. Both corrections
come from Brian Holman's port of the Federal Service Directory.

- **ADD, SUBTRACT, MOVE and the other statements that store in a COMP
  item could store a wrong number**, without a message, when the item is
  in a table, is not on its halfword or fullword boundary, and has a
  subscript that is DISPLAY, COMP-3, or a COMP item off its own boundary.
  Earlier packages have this too. Recompile a program that does it.
- Large programs, of 2,048 statements or more, have more room: their
  nonnumeric literals and the cells that end a PERFORM are kept with the
  code, and no longer fill the constants region.

## 2026-12-28 -- the 1974 standard, checked against the validation suite

`35bf5e6`, SHA256 `bbd183b49acb1421…`, 770,160 bytes, 254 tests.
COBC370.aws SHA256 `0f3c47b311862faf…`, 769,767 bytes.

Worth taking if you use VSAM files or tables: the entries in bold are
statements that gave a wrong answer without a message. The compiler has
been put through the CCVS programs for the Nucleus, tables, files, SORT,
the Report Writer, COPY and CALL on MVS, and against IKFCBL00 with
programs written at random. The CCVS programs that still fail test
COBOL-85, the ASCII sequence, or a limit the manual lists.

Results that may change in a program that worked: a numeric literal moved
to a longer `PIC X` item is no longer padded with zeros on the left; a
numeric item moved to a group is copied byte for byte; `LINAGE` puts out
the first page's top margin; and a record with a `COMP` item that has P
in its PICTURE may be shorter. Each is the standard's rule and, but for
`LINAGE`, which it does not have, IKFCBL00's.

- **Larger programs**, from Brian Holman's port of the Federal Service
  Directory: 16,384 data items (was 1,024), 24,576 statements or 49,152
  with `-s` (4,096), 4,096 paragraphs (1,024), 32,768 conditions and
  32,768 expression operands and operators (4,096 of each), 256 halfword
  constants (64). The big tables are now allocated as they fill.
- The constants region holds more: in a program with many CALLs, their
  parameter lists are kept beside the code; in one of 2,048 statements or
  more, so are the cells PERFORM and GO TO use; and addresses nothing
  refers to are left out. Also by Brian Holman.
- A program check in the last instruction of a statement is reported with
  that statement's line; the next one's was given. So is one past source
  line 32,767.
- **A keyed update broke READ NEXT.** In a VSAM file opened I-O with
  ACCESS DYNAMIC, the READ NEXT after a keyed REWRITE or DELETE took AT
  END with status 30. An update by key does not move the file's position,
  so READ NEXT now goes on from where it was, as the standard has it.
- READ NEXT after an OPEN I-O or a START returns the record found then. It
  returned one written before that record in the meantime.
- **An indexed file opened OUTPUT with ACCESS RANDOM or DYNAMIC takes its
  records in any order**, as the standard has it; a key lower than the
  last was status 21. Not yet for a file with alternate keys.
- **A VSAM file that has never held a record** opens INPUT, and I-O, as a
  file with no records. OPEN INPUT gave status 30, and an indexed file
  opened I-O refused every WRITE with status 30.
- A sequential REWRITE that changes the key is status 21, as the manual
  said, and the next READ goes on to the next record. Both gave 30.
- **A WRITE beside a record just READ by key was refused** with status 30,
  under ACCESS RANDOM or DYNAMIC with the file opened I-O. It is written.
- **A keyed READ, REWRITE or DELETE after a START NOT LESS THAN or GREATER
  THAN could take the next higher record** when there was none with the
  key: a DELETE of 45 deleted 50. It is INVALID KEY, status 23.
- OPEN OUTPUT of an indexed file with ACCESS RANDOM loads it; every WRITE
  gave status 30.
- **WRITE FROM, REWRITE FROM and READ INTO move by the rules of MOVE**, so
  a COMP or COMP-3 item is converted and an edited one edited. They copied
  the bytes. REWRITE FROM fills the record it names, not the file's first.
- A WRITE or REWRITE of a VSAM record shorter than the file's longest is
  written at its own length; it carried the end of an earlier record.
- INSPECT of a signed item looks at its digits and keeps its sign; the
  sign was scanned, and replaced, as a character. EXAMINE is as IBM's.
- Report SUM: a detail that UPON names twice is added twice, as the
  standard has it (it was added once). BLANK WHEN ZERO, JUSTIFIED and the
  other clauses may follow SUM or UPON; an item may have several SUM
  clauses, each with its own UPON; and UPON may name a detail OF report.
- **A report item past column 132 was stored past the print buffer**,
  silently. It is refused; so are COLUMN 0, items that overlap, and an
  absolute LINE outside the part of the page its group may use, or one
  that is not a number. Items out of COLUMN order, and two placings of a
  line that IKFCBL00 prints, get a warning and print as they do there.
- Report Writer, by the 1974 rules, found with random reports from the
  SLOW-32 project's tester: **SOURCE LINE-COUNTER is the number of the
  line it is on** (it was the line before); a USE procedure for a CONTROL
  or REPORT FOOTING sees the controls as they were before the break;
  GENERATE report-name executes the DETAIL's USE procedure; LINE PLUS 0
  prints over the line before (it went to the next); and a suppressed
  REPORT HEADING or FOOTING that has a page to itself starts no page.
- After an error in the REPORT SECTION the entries that follow are read as
  report entries, so one mistake no longer brings a page of messages.
- **SORT and MERGE take as many USING files as they should.** Their code had
  to fit one 4K block, so a SORT of four files was refused, or of three with
  GIVING and records of 400 bytes; and a MERGE of four files was always
  refused, though the manual says sixteen. A program may have 64 files (was
  16), as long as their work areas fit.
- **An output procedure may end before the last record**, and the SORT ends
  with it, as the standard says; the sort abended U0047, as it does under
  IKFCBL00. The records left are dropped.
- **A MOVE of a COMP, COMP-3 or signed item, or a numeric literal, to a
  group** moves its bytes, or the literal's digits, as the standard and
  IKFCBL00 have it. A COMP-3 item was converted, one with decimals was
  refused, and a literal was stored as a number as wide as the group. A
  group moved to an alphanumeric edited item is no longer edited.
- **A group with an OCCURS DEPENDING ON table is as long as its count says
  in every statement.** Only the MOVE of one item to another looked at the
  count: DISPLAY, STRING, UNSTRING, INSPECT, EXAMINE, TRANSFORM, EXHIBIT,
  ACCEPT, the class tests and a MOVE of a literal used the longest length,
  so MOVE SPACES cleared entries that were not in use. Such a group may
  now be compared, and moved to a JUSTIFIED item.
- **An operand of arithmetic must be numeric.** ADD, COMPUTE, PERFORM TIMES
  and the rest took alphanumeric and edited items; IKFCBL00 refuses them.
- **A numeric edited item is compared as characters**, and so is one with
  BLANK WHEN ZERO, which the standard calls numeric edited. They were
  compared as numbers, and a blank one abended S0C7.
- A SYNCHRONIZED item in a table whose occurrences would put it off its
  boundary is refused; IKFCBL00 adds slack bytes there. So is a COMP-1 or
  COMP-2 item off its boundary.
- **RENAMES names an item of its own record.** With an item of the same name
  in an earlier record it took that one, so the 66 item was the wrong bytes.
  The names may be qualified, and so may the 66 item's own.
- MOVE, ADD and SUBTRACT CORRESPONDING take a group that is a redefinition,
  or an FD's second record; no item of it corresponded.
- **A numeric literal or ZERO moved to a longer alphanumeric item was padded
  with zeros on the left.** `MOVE 678` to a `PIC X(5)` left `00678`; it is
  `678` and two spaces, as the standard says and IKFCBL00 does. A shorter
  item kept the right-hand digits, and now has the left-hand ones. The same
  for JUSTIFIED items (spaces at the left) and edited ones.
- **A called program without a USING returns to its caller.** EXIT PROGRAM did
  nothing in one, so it ran on, and at its end stopped the whole run; GOBACK
  closed the caller's DISPLAY output. A program now finds out as it runs
  whether it was called. In a main program with a USING, for the PARM, EXIT
  PROGRAM now does nothing, as it should.
- **Several results of one statement are worked out once.** `ADD D TO D R`
  added the new D to R; `COMPUTE A B = A + 1`, `DIVIDE A BY B GIVING A
  REMAINDER R` and `MOVE T (I) TO I X` went wrong the same way, wherever an
  earlier receiver was also an operand or a subscript of one (II-51, II-74).
- **A program called by name from two load modules** was loaded once for
  each, so it had two WORKING-STORAGEs, and a CANCEL reached one of them.
  It is now one program with one state for the whole run unit, as the
  standard has it.
- **COPY REPLACING works by text-words** (X-3). It took a line at a time and
  compared pseudo-text as characters: `==A==` changed the A in BANANA, text
  running over a line end or with a comma in it was never found, and
  `REPLACING 1 BY 2` made 2.5 of 1.5. An operand now matches whole words,
  over any spacing and line ends. A qualified or subscripted identifier can
  be an operand, a literal may hold a quotation mark, and what is put in may
  be longer than the line. A debugging line in the member takes part in the
  matching (X-4). The CCVS library-module programs that are 1974 COBOL now
  all compile, and all pass their own tests on MVS.
- **`SEARCH T VARYING I`, I an index of T itself,** stepped the index twice,
  so every other entry was passed over. An index of the table's own, the
  first or another, is now the one that searches (III-9).
- **`LINAGE` takes data items,** read at OPEN and at each new page (IV-15), and
  `LINAGE-COUNTER OF file-name`. Two corrections with it: `BEFORE ADVANCING`
  moves the page and `LINAGE-COUNTER` in its own `WRITE`, not in the next one,
  and the first page has its `LINES AT TOP`.
- `SELECT`'s clauses may come in any order, and `PERFORM A THRU B` may name a B
  that stands before A.
- **`COUNT IN` of an `UNSTRING` receiver that got no characters** was given the
  count of an earlier `UNSTRING`. It stays as it was, as the receiver does.
- When an `UNSTRING` stores in an item that subscripts another of its items,
  each is found when the standard says (rule 19): `POINTER` and `TALLYING` at
  the start, a receiver and its `DELIMITER IN` and `COUNT IN` just before each
  is stored. `INSPECT` finds its counters before it adds to any.
- **Two sections may have paragraphs of the same name:** the second was refused
  as a duplicate. `PERFORM`, `GO TO`, `ALTER`, `SORT` and `MERGE` take
  `P OF S` and `P IN S`; within its own section a paragraph needs no
  qualifier.
- A `READ`, `WRITE`, `REWRITE`, `DELETE` or `START` of a file that is not open
  ends the program with `COBC370: FILE IS NOT OPEN, DD ddname` and abend
  U0035. It was a branch to nowhere: an 0C1 outside the program, or a loop.
- Paragraphs with many I/O statements are no longer refused as over 4K when
  they are not: each I/O macro was counted as 160 bytes.
- `OPEN EXTEND` of a relative or indexed file is refused: the standard gives it
  to sequential files only, and on a relative file every `WRITE` failed.
- `LINAGE` on a file assigned to VSAM is refused; its code did not assemble.
- **`T (5, J + 1)` ignored J:** an index and an integer in the second or third
  subscript came out as the integer alone.
- `START` takes the first part of a RECORD KEY or an alternate key, and
  compares over that part alone (VI-30, rule 5).
- A report file assigned to VSAM (`ASSIGN TO OUTF`) crashed the compiler; it
  is refused, with the ASSIGN to write. `GENERATE`, `INITIATE` and
  `TERMINATE` in a `USE BEFORE REPORTING` procedure, and `SUPPRESS` in any
  other, are refused (VIII 3.5.3, 3.3.3).
- `BLOCK CONTAINS n CHARACTERS` too small for a file's longest variable record
  is refused; it was an S013 at OPEN.
- **An FD's clauses are all read.** A word the FD did not know was passed over,
  so COBOL-85's `RECORD IS VARYING ... DEPENDING ON`, `EXTERNAL` and `GLOBAL`
  were taken without a message and did nothing. They are refused by name.
- A subscript with a separate sign ended the program with an 0C7.
- **UNSTRING into a JUSTIFIED item** put the characters at the left. They now
  go in as a MOVE puts them, and a numeric DISPLAY item can be a receiver.
- **`SET I J TO N (I)`** set J by the new I. The value sent is the one at the
  start of the statement (III-12).
- **A program named like a label of the compiler's own**, T0001 or L0001, did
  not assemble; nor did one that called such a program.
- Taken now, as 1974 COBOL has them: subscripted operands and counters in
  INSPECT; 9 among the A and X of a PICTURE; P in an edited PICTURE; LEADING
  and TRAILING without SIGN IS; VALUE ALL before a figurative constant; USAGE
  INDEX on a group; groups to 49 levels; a qualified sender in SET; INVALID
  without KEY. A MOVE CORRESPONDING that moves nothing is a warning.
- A name may have ten qualifiers. It was four, and the standard requires five.
- **`SUBTRACT 1 FROM 100 GIVING X`** was refused: the item subtracted from may
  be a literal when there is a GIVING.
- **The P positions of a PICTURE are not stored digits.** A `COMP` item was a
  fullword where a halfword was right, and an item with P kept too many
  digits and missed size errors: 123456000 moved to `9(2)P(3) COMP-3` was
  456000, and is 56000. A record with a `COMP` item with P may change layout;
  it is now IKFCBL00's.
- A called program that runs off its end returns to its caller, as
  IKFCBL00's does; it stopped the run.
- A signed DISPLAY item moved to a JUSTIFIED item of another size lost its
  sign at the wrong character: +5 to a `PIC X(5) JUSTIFIED` was `0   E`.
- A COMP-3 item of an even number of digits kept one digit more than its
  PICTURE: 99999 moved to `S9(2) COMP-3` was 999, and 99 + 1 was 100.
- ZERO, QUOTE and ALL literals moved to an alphanumeric edited item go round
  the insertion characters; they had replaced them.
- JUSTIFIED items longer than 256 bytes take any MOVE.
- A signed DISPLAY integer may be compared with text (II-42).
- Now refused, as IKFCBL00 does: a numeric item, literal or ZERO moved to an
  ALPHABETIC item. Also a non-integer literal moved to an alphanumeric item
  (II-75, rule 3c), which IKFCBL00 allows.
- An edited PICTURE of more than 24 characters or so was an internal error.

## 2026-12-24 -- silent storage faults, and fixes from the FSD port

`f52b918`, SHA256 `2ab5384b58f591df…`, 673,200 bytes, 211 tests.
COBC370.aws SHA256 `3436d9305a67c446…`, 673,375 bytes.

Worth taking if you use tables: several faults that wrote or compared the
wrong storage without a message are fixed. Look for an OCCURS on an
elementary item that is edited, `COMP`, signed with a SIGN clause, or
signed and over 16 digits; and for `AND`/`OR` conditions in programs with
more than 4K of data. Brian Holman's port of the Federal Service
Directory found the first of them and brought most of the fixes.

- Report VALUE ZERO in a numeric or numeric-edited field is the number,
  moved and edited as IKFCBL00 does it: `PIC ZZ9 VALUE ZERO` prints `  0`,
  where it printed `000`. VALUE SPACE there is a caution, and zero.
- The manual's PDF, `cobc370-manual.pdf`, is in cobc370-mvs.zip (it was
  added to the 2026-12-13 zip after release), and `make mvs` puts it there.
- **Storing into an item that itself has OCCURS could overwrite its
  neighbours, silently.** A number stored in an edited item
  (`05 E PIC ZZ,ZZ9 OCCURS 2`) by MOVE or arithmetic wrote the whole
  table's length; larger tables were refused. A literal or ZERO moved to
  `PIC S9(4) COMP OCCURS 2` wrote a fullword, so the element got zero and
  the next item the value. An OCCURS on a group above was always right.
- **A table of signed items could be given too little storage, silently.**
  `PIC S9(5) SIGN LEADING OCCURS 9`, SIGN SEPARATE, and signed items of
  17 or 18 digits, with the OCCURS on the item itself, reserved storage
  for a fraction of the table; what followed was misplaced and overwritten.
  The compiler now checks each numeric item's constant against its size.
- Storing into a subscripted unsigned item of 17 or 18 digits generated an
  invalid operand.
- MOVE of an alphanumeric item to any numeric or numeric-edited item, as
  an unsigned integer (II-75); only unsigned DISPLAY was taken. A
  character that is no digit counts by its low four bits, as on IKFCBL00.
  Reported by Brian Holman.
- MOVE of a group to a numeric item moves the characters from the left,
  no conversion (II-75), whatever the item. IKFCBL00 right-justifies them
  into signed, COMP and COMP-3 items; the standard is followed. A group
  moved to a longer unsigned item is now space filled, not zero filled.
  Reported by Brian Holman.
- MOVE of an unsigned DISPLAY item to a signed one stores a plus sign
  (C zone) as every other store does; it left the F zone.
- Zero in an asterisk picture with no 9 keeps its decimal point, as
  IKFCBL00 prints it: `**,***.**` is `******.**`, where it was all
  asterisks.
- ADD and SUBTRACT of packed items at one scale assemble when the sender,
  the table and the subscript are in three different 4K windows.
- Fixes by Brian Holman, from porting the Federal Service Directory:
  - A compound condition with a skipped operand (`A AND (B OR C) AND D`)
    could compare the wrong storage, silently, when its items were more
    than 4K apart. The data bases are now reloaded where the paths rejoin.
  - An alphanumeric item moved to a shorter unsigned DISPLAY integer keeps
    its low-order digits, as IKFCBL00 does: '00127384' to `PIC 9(6)` is
    127384, where it was 001273.
  - A MOVE or comparison of a subscripted item with a plain one, with the
    items and the subscript in three different 4K windows, no longer fails
    to assemble.
  - A long literal in a MOVE no longer runs the generated comment into
    column 72, where the assembler dropped the next instruction.
  - Unsigned DISPLAY MOVEs between a table and a plain item, and unsigned
    results stored in an item that crosses a 4K boundary, assemble.
  - LINKAGE items past the first 4K of their parameter can be used.
  - A MOVE that space-fills more than 256 bytes, from an item or a
    literal, is compiled; it was refused. A fill crossing a 4K boundary
    assembles.
  - Alphanumeric items longer than 256 bytes are compared with each
    other, with literals and with figurative constants.
  - Text is compared with integer literals and with unsigned DISPLAY
    integers, as characters (II-42). A literal's sign is dropped.
  - A COMP subscript off its boundary is moved to aligned storage first,
    as other COMP references are.

## 2026-12-13 -- the reference manual

`814581c`, SHA256 `87f78e41b232f44a…`, 658,880 bytes, 185 tests.
COBC370.aws SHA256 `e3108498970e2e4f…`, 659,139 bytes.

The COBC370 Language Reference, thirteen chapters and two appendices,
is attached to the release (`cobc370-manual.pdf`; `make -C src manual`
builds it from `docs/manual`). Every example in it is compiled by the
tests, and those that run were run on TK5 and their print held to the
book. Writing it measured each rule against IKFCBL00 on TK5 first, and
what that turned up is below.

- **IKFCBL00's names and comment-entries.** External names are made as
  IKFCBL00 makes them: the first 8 characters, a hyphen a zero, a leading
  digit a letter (PAY-ROLL is PAY0ROLL); both were refused. Comment-entries
  (REMARKS, AUTHOR ...) are no longer tokenized, so an apostrophe or the
  word DATA in one does no harm.
- **SPECIAL-NAMES.** Alphabet-names are read, all four forms; PROGRAM
  COLLATING SEQUENCE and CODE-SET, which were ignored, take a native one
  and refuse any other. A switch with only a condition-name was misread.
  UPON CONSOLE and the other device names work without an entry.
- **Data descriptions.** VALUE on a group, and a nonnumeric VALUE on a
  numeric-edited item, are taken. VALUE in or under a REDEFINES is
  refused, and in the FILE or LINKAGE SECTION is a warning, as IKFCBL00
  has them. SYNC on an elementary binary item is refused rather than
  ignored. An entry with no PICTURE and nothing under it is an error. A
  misspelt section header no longer skips the Data Division in silence.
- **Procedures.** STOP literal (it waits for the operator, as IKFCBL00's
  does); IF ... OTHERWISE; DISPLAY of numeric literals and figurative
  constants; relative indexing (I + 1); START KEY GREATER THAN; READ NEXT
  in relative and indexed files; CALL ... ON OVERFLOW. A table item used
  without its subscripts is refused; it compiled to its first occurrence.
- **Run-time fixes.** LINAGE runs END-OF-PAGE on every page overflow, as
  IV-36 has it, not only at the footing. A DYNAMIC relative file opened
  OUTPUT writes to the slot its key names; it wrote 1, 2, 3. STOP RUN in a
  called program ends the run unit; it returned to its caller. ACCEPT past
  the last card leaves its item as it was, as IKFCBL00 does. MOVE ALL
  literal past 256 bytes kept its pattern only when the literal's length
  divided 256; MOVE of a figurative constant to an item over 4095 bytes
  was refused.
- **Report Writer.** VALUE in a report group takes a figurative constant.
- **Segmentation.** A declarative section numbered 50 or more is a warning
  and goes to segment 0; an ALTER into an independent segment from
  another is refused, both as IKFCBL00 has them.
- **Reserved words.** The 1974 standard's 300 and IBM's 31 can no longer
  name anything: `01 HEADING` compiled. COBOL-85's words stay free. A
  numeric literal over 18 digits and a nonnumeric one over 120 characters
  are refused; both were taken.
- **COBOL-85 named.** Its verbs, scope terminators, inline PERFORM, END
  PROGRAM, >=, reference modification, BY CONTENT and the rest are
  refused with a message saying they are COBOL-85, not as unknown words.
- **Windows.** The host compiler's error recovery no longer crashes now
  and then on Windows (MinGW's longjmp).

## 2026-10-28 -- return codes and a tape

`ed954d7`, SHA256 `aa03e5e0e01be8ae…`, 627,920 bytes, 184 tests.
COBC370.aws SHA256 `3e6e55fcf5e1ba05…`, 628,355 bytes.

- The package on a standard-label tape for Hercules, COBC370.aws, volume
  COBC70: the load library IEBCOPY unloaded, and COBCCLG. Mount it and one
  IEBCOPY job installs the compiler, with no file transfer and no RECEIVE
  (INSTALL.txt, section 0). The XMIT is still there for whoever prefers
  it. The tape is made the way fort370's is, which Bob Polmanter asked for
  there; on TK5 the restore, the replacing restore and the port sweep of
  the restored compiler all passed.
- `make -C src mvs` builds the whole package with the clock pinned: the
  XMIT, the tape and cobc370-mvs.zip, the same bytes each time.
- Return codes on IKFCBL00's scale, the worst severity reported, so JCL
  written for IBM's compiler tests cobc370 rightly. It ended 1 for any
  error and 2 for an I/O failure. Now: 0 clean; 4 warnings; 8 cautions,
  where the compiler made something of a doubtful entry and still writes
  the assembler; 12 errors, nothing written; 16 no compile at all (a table
  of the compiler's own full, the source or SYSPUNCH not to be had, a
  failure inside). IKFCBL00's codes measured on TK5: W 4, C 8, E 12.
  Suggested for fort370 on H390-MVS by Bob Polmanter.
- The first warning and cautions, each one IKFCBL00 also gives: a last
  sentence without its period (IKF1043I-W, 4), taken as ended where it
  had been taken silently; a VALUE literal longer than its item
  (IKF2126I-C, 8); a numeric VALUE with more digits than its PICTURE
  (IKF2129I-C, 8). The values are laid down as before, cut to the
  PICTURE. None of the test programs or the production corpus draws one.
- COBCCLG tests the compile as IBM's COBUCLG does, `COND=(5,LT,COBC)`:
  it goes on after a 4 and stops at 8 or more. It had stopped at
  anything but 0.
- A DD that is missing is said to be: "dd:SYSPUNCH: cannot be opened (is
  its DD statement there?)", where libc370 left perror() with "No Error".

## 2026-10-16 -- the new toolchain

`78e91d1`, SHA256 `f80ae7f1aa5c9b95…`, 627,520 bytes, 184 tests.

- Built with mvslovers' cc370 1.6.3 and libc370 2.16.0, which replace the
  September builds. Compiling takes less than half the CPU it did:
  BIGPARA 0.36 s against 0.83 s, COBXREF 0.34 s against 0.78 s, HELLO
  0.02 s against 0.07 s, each pair measured in the same job on TK5. The
  gain is in libc370's stream layer, which handles every line the
  compiler reads and writes, and it holds for small programs and large
  ones. The compile step is 28K smaller. The module is 12.5K larger,
  all of it libc370's. The compiler's own code is essentially unchanged.
- `-MMD`, with `-MF`, `-MT` and `-MP` as GCC spells them: a make rule naming
  the source and every copybook a compile opened, for incremental builds
  (mvslovers' mbt, #46).
- `COPY` on a case-sensitive filesystem: the text-name, upper case by then,
  is also tried in lower case, so a copybook stored as `cpyws.cpy` is found
  on Linux; it had resolved only because macOS ignores case (#46). Measured
  in a Linux container: three of the tests failed before.
- `make check-asm`: every test program compiles to exactly its committed
  assembler; a GitHub Actions job runs it, with the host checks, on Linux
  and macOS.
- Two COBOL programs that both carry the runtime, linked into one module:
  the linkage editor keeps one `COBRT` and drops the other. Now in the CALL
  round trip (`subdsp`, `maindsp`).
- Host binaries. CI now builds and checks Linux (x86_64, arm64), macOS
  (arm64, x86_64) and Windows (x86_64), and a date tag publishes a GitHub
  release of the binaries that passed, each on its own platform. On a host
  the assembler is written in binary mode, so Windows produces the same
  bytes as the others; a source path there may use backslashes.

## 2026-10-09

`3a0e09b`, SHA256 `b51dda9d95bf64e1…`, 614,560 bytes, 182 tests.

- `MOVE` of a literal or `ZERO` to a halfword or fullword `COMP` item that
  sits under a group `OCCURS`, with a data-name subscript, assembled to
  IFO178: the one-`MVC` path (2026-09-29) built the receiver as `0(6)(4)`
  -- a no-length reference with the length appended -- which is only a
  valid form for an unsubscripted item. Now `0(4,6)`. Found by GL040 in the
  production corpus (`MOVE 0 TO YT-LINEAR-DATE (WS-IDX)`), which the sweep
  had no example of; `complsub` pins it. A `COMP` item that itself carries
  the `OCCURS` never took this path, because its width is the table's.

## 2026-09-29 NOTRUNC

`cd4fbc9`, SHA256 `ff4db3a53f9d8dc7…`, 614,560 bytes, 181 tests.

- `COMP` items follow IBM's `NOTRUNC`, IKFCBL00's default on this system
  (#45): an arithmetic result or a literal stored into a `COMP` item keeps
  its binary value past the PICTURE, wrapping at 16 or 32 bits; `ON SIZE
  ERROR` still tests the PICTURE; `MOVE` of an item still truncates to the
  receiving PICTURE. Measured on IKFCBL00 case by case (`notrunc`). Before,
  cobc370 truncated to the PICTURE everywhere but the binary `ADD`.

## 2026-09-29

`23f935e`, SHA256 `6bf7e5568d27e6f9…`, 614,320 bytes, 180 tests.

- `MOVE` of a numeric literal or `ZERO` to a halfword or fullword `COMP`
  item is one `MVC` from a binary constant, as IBM's compilers do (Harry E,
  H390-MVS). IBM's default `NOTRUNC` keeps what fits the binary item where
  cobc370 then truncated to the PICTURE: recorded as #45.
- `MOVE` of an item of 4096 bytes or more assembled to IFO208: its length
  was loaded with `LA`, whose reach is 4095 (Harry E). Fixed, with a test.
- An output error, such as SYSPUNCH out of space, now ends the compile with
  RC 2 instead of 0 and a truncated deck (#44, from Mike Grossmann).

## 2026-09-26 IBM-extensions

`e9a66f9`, SHA256 `f58f4084c10c1549…`, 613,920 bytes, 178 tests.

- IKFCBL00's own statements: `EXHIBIT` (`NAMED`, `CHANGED`), `TRANSFORM`,
  `ON ... AND EVERY ... UNTIL`, `READY`/`RESET TRACE` and `NOTE`, each
  measured against IBM's compiler first.

## 2026-09-26 Segmentation

`e8410f3`, SHA256 `179fcc85a39de99a…`, 598,720 bytes, 175 tests.

- Segmentation at Level 2: `SEGMENT-LIMIT`, and an independent segment
  (50 to 99) back in its initial state whenever control reaches it from
  another segment, as IBM's overlays behave.
- An `INSPECT` test separating one pass from a pass per phrase (#42).

## 2026-09-26 Sort-Merge

`831b145`, SHA256 `1fdcb21fe0402665…`, 584,960 bytes, 173 tests.

- `MERGE`, done by the compiler itself, since the system sort merges only
  when JCL starts it (#25).
- `STOP RUN` closes the runtime in every program; a PARM test.
- Built with cc370 `335e7d0`, which fixed the 64-bit shift found here.

## 2026-09-26 floating-point

`a211d1f`, SHA256 `8169e5a8f05769ac…`, 583,680 bytes, 168 tests.

- `COMP-1` and `COMP-2`, IBM's hexadecimal floating point (#40), for John
  Pratt's COBCAL74.
- Every error in a compile is reported, not only the first (#41).
- `INSPECT` makes one ordered pass per phrase (#32); an implicit `STOP RUN`
  at the end, 64 `CALL` arguments (#39); `VALUE` with `OCCURS` and `OCCURS`
  at level 01/77 refused, as IBM refuses them (#34).

## 2026-09-26 audit

`259eb4b`, SHA256 `0a1b7586e7a7dcbf…`, 538,720 bytes, 160 tests.

- The audit's fixes across arithmetic, editing, `MOVE`, conditions,
  `PERFORM`, data layout, code size, VSAM, QSAM and ISAM.
- Literal `**` folded in decimal digits, and the runtime's 64-bit millicode
  kept clear of a cc370 shift bug (reported upstream as cc370#468).

## 2026-09-25 night

`d471118`, SHA256 `d6e7308f117b152d…`, 523,360 bytes, 141 tests.

- `CALL` leaves the called program's return code in `RETURN-CODE`, and
  each program's WORKING-STORAGE is its own (found by Vince Coen's code).

## 2026-09-25 late

`79b896d`, SHA256 `14cf5a983794a0b4…`, 523,280 bytes, 141 tests.

- Report files are 133 bytes, `RECFM=FA`, as IKFCBL00's are.

## 2026-09-25 evening

`7bb01cc`, SHA256 `fed3b3a5cc165f21…`, 523,280 bytes, 140 tests.

- `SORT`, `RELEASE` and `RETURN` through the system sort.
- A code base per paragraph, so a program's code has no size limit.
- `WRITE ... ADVANCING` as IBM writes it.
- Vince Coen's COBXREF joins the tests.
- The module links with `--sparse-text`: 5.5 MB down to 523 KB.

## 2026-09-25

`2dac69c`, SHA256 `8e83a02ef0883953…`, 5,232,960 bytes, 133 tests.

- `EXAMINE` and `TALLY`, `DISPLAY` of `COMP` items, and `GO TO DEPENDING`
  past eight names (from Ed Liss's programs).

## 2026-09-24

`8fee693`, SHA256 `6568aae58d9ed99d…`, 5,228,240 bytes, 130 tests.

- `01 NAME COPY MEMBER`, `ID DIVISION`, `EJECT`, `SKIP1`-`SKIP3` and
  `RETURN-CODE`: IBM spellings Ed Liss's programs used.

## 2026-09-22

`c4f3cfc`, SHA256 `e54a842a5b5b3903…`, 5,226,080 bytes, 126 tests.

- The first package: COBC370 as a load module that runs on MVS 3.8j.
