# COBC370 and IKFCBL00

Most programs that COBC370 will meet were written for IBM's ANS COBOL,
IKFCBL00, and most readers of this manual know that compiler.  This
chapter says where the two part.  The later chapters describe the
language whole.

The short version: IKFCBL00 is a compiler of the 1968 standard, and
COBC370 one of the 1974 standard.  COBC370 also accepts the parts of
IBM's own language that programs for IKFCBL00 use.  So a program that
compiles under IKFCBL00 should compile under COBC370 and print the same
thing, and when it does not, that is a bug to report, unless this
chapter lists it.

## What COBC370 implements

The 1974 standard is a Nucleus and eleven modules, each with levels.
COBC370 implements:

| Module | Level |
|---|---|
| Nucleus, Table Handling, Sequential I-O | 2, the highest |
| Relative I-O, Indexed I-O | 2 |
| Inter-Program Communication, Library, Segmentation | 2 |
| Report Writer | 1, its only level |
| Sort-Merge | 2, less `COLLATING SEQUENCE` |
| Debug, Communication | none (the null level) |

Indexed I-O is done with VSAM key-sequenced data sets, or with ISAM in
IBM's own dialect of IKFCBL00 (`NOMINAL KEY`, `DA-I-` names); Relative
I-O with VSAM relative-record data sets.  The two null levels conform:
the standard lets an implementation leave out every module but the
Nucleus, Table Handling and Sequential I-O.

## What COBC370 takes that IKFCBL00 does not

What the 1974 standard added over 1968 is in COBC370, and IKFCBL00 does
not have it.  Among it:

- `FILE STATUS`, on every kind of file.  IKFCBL00 refuses the clause
  (IKF1017I-E).
- `INSPECT`, beside IBM's `EXAMINE`.
- `MERGE`, `LINAGE` with `END-OF-PAGE`, and the `SIGN` clause.
- `CALL identifier`, the program named at run time.
- VSAM: key-sequenced, entry-sequenced and relative-record files as
  `SELECT`, `FD` and the I-O verbs, with alternate keys.  IKFCBL00
  cannot open a VSAM data set at all.

Here a QSAM file has a `FILE STATUS`, which IKFCBL00 would refuse:

```{.cobol .body .compile .run dd="INFILE DUMMY,DCB=(RECFM=FB,LRECL=80,BLKSIZE=800)"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT IN-FILE ASSIGN TO UT-S-INFILE
               FILE STATUS IS IN-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  IN-FILE
           LABEL RECORDS ARE STANDARD
           RECORD CONTAINS 80 CHARACTERS.
       01  IN-RECORD       PIC X(80).
       WORKING-STORAGE SECTION.
       01  IN-STATUS       PIC XX.
       PROCEDURE DIVISION.
           OPEN INPUT IN-FILE.
           DISPLAY 'OPEN ' IN-STATUS.
           READ IN-FILE AT END DISPLAY 'END OF FILE'.
           DISPLAY 'READ ' IN-STATUS.
           CLOSE IN-FILE.
           STOP RUN.
```

```{.output}
OPEN 00
END OF FILE
READ 10
```

COBC370 also lifts some of IKFCBL00's limits.  A `PICTURE` repetition
count may have more than five digits and an `OCCURS` may pass 32,768,
where IKFCBL00 cuts both (IKF2021I-C, IKF1140I-E); WORKING-STORAGE is
bounded by the region, not by the compiler.

## IBM's language

COBC370 accepts the parts of IKFCBL00's language that are not in either
standard, as IKFCBL00 does them.  Each was measured on IKFCBL00 before
it was written, and the tests hold COBC370 to IBM's output:

- `EXAMINE` with `TALLYING` and `REPLACING`, and the special register
  `TALLY`.
- `TRANSFORM`.
- `EXHIBIT`, with `NAMED`, `CHANGED` and `CHANGED NAMED`.
- `ON` with `AND EVERY`, `UNTIL`, `ELSE` and `OTHERWISE`.
- `READY TRACE` and `RESET TRACE`.
- `NOTE`; `EJECT` and `SKIP1` to `SKIP3`.
- `GOBACK`, and the special register `RETURN-CODE`.
- `CURRENT-DATE` and `TIME-OF-DAY`.
- `ID DIVISION` for `IDENTIFICATION DIVISION`.
- `01 NAME COPY MEMBER.`, IBM's form of `COPY` for a record.
- The ISAM dialect: `NOMINAL KEY`, `TRACK-AREA` and the `DA-I-` names.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  X               PIC X(8) VALUE 'ABCABCAB'.
       01  N               PIC 9(3) VALUE 42.
       PROCEDURE DIVISION.
           TRANSFORM X FROM 'ABC' TO 'XYZ'.
           EXHIBIT NAMED X N.
           EXAMINE X TALLYING ALL 'Y'.
           DISPLAY 'TALLY ' TALLY.
           STOP RUN.
```

```{.output}
X = XYZXYZXY N = 042
TALLY 00003
```

What came later from IBM is not taken: OS/VS COBOL's `WHEN-COMPILED`,
for one, and `COMP-4`.  IKFCBL00 refuses both too.

```{.cobol .body .refuse expect="COMP-4"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  H               PIC S9(4) COMP-4.
       PROCEDURE DIVISION.
           STOP RUN.
```

## Where COBC370 does what IKFCBL00 does

Where the 1974 text leaves a thing to the implementor, or IBM's
programs lean on IBM's behaviour, COBC370 does what IKFCBL00 does.

**Binary items keep their binary value.**  IKFCBL00's default on this
system is `NOTRUNC`: a `COMP` item holds whatever its halfword or
fullword holds, past its `PICTURE`.  Programs use a `PIC S9(4) COMP`
as "a halfword", with counts past 9999 in it, so COBC370 does the
same.  `ON SIZE ERROR` still tests the `PICTURE`, and a `MOVE` to an
item of another kind still truncates to the receiver's `PICTURE`.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  H               PIC S9(4) COMP VALUE 9999.
       01  W               PIC 9(5) VALUE 0.
       PROCEDURE DIVISION.
           ADD 1 TO H.
           IF H > 9999 DISPLAY 'H IS PAST ITS PICTURE'.
           ADD H TO W.
           DISPLAY 'W ' W.
           STOP RUN.
```

```{.output}
H IS PAST ITS PICTURE
W 10000
```

**A signed `DISPLAY` item prints with its sign overpunched** on the last
digit, as IKFCBL00 prints it: `+12345` in a `PIC S9(5)` shows as
`1234E`, and `-12345` as `1234N`.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  P               PIC S9(5) VALUE +12345.
       01  M               PIC S9(5) VALUE -12345.
       PROCEDURE DIVISION.
           DISPLAY P ' ' M.
           STOP RUN.
```

```{.output}
1234E 1234N
```

**The return code** is IKFCBL00's.  A program ends with the value of
`RETURN-CODE`, and each `CALL` leaves the called program's register 15
there, so a program that calls ends with its last callee's code unless
it sets its own.  Falling off the end of the last paragraph is a
`GOBACK`: it ends the run, or in a called program returns to the caller.

**The compiler's return code** is on IKFCBL00's scale as well, so JCL
written for IBM's compiler tests it rightly: 0 clean; 4 warnings; 8
cautions, where the compiler made something of a doubtful entry and
still writes the assembler; 12 errors; 16 no compile at all.
Section 2 has the details.  A last sentence without its period is a
warning under both compilers (IKF1043I-W):

```{.cobol .body .warn expect="has no period"}
       PROCEDURE DIVISION.
           DISPLAY 'HELLO'
           STOP RUN
```

and a `VALUE` with more integer digits than its `PICTURE` a caution
(IKF2129I-C):

```{.cobol .body .caution expect="more integer digits"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(3) VALUE 12345.
       PROCEDURE DIVISION.
           STOP RUN.
```

## Where the two differ on purpose

**The Report Writer.**  IKFCBL00's Report Writer is the 1968 one, and
COBC370's is the 1974 one, presented by the standard's tables.  The two
print the same pages for most reports.  Where the rules changed, COBC370
follows 1974: a summary report's `SUM` counters add up on `GENERATE
report-name` as though a detail line had been generated (IKFCBL00's
print zero), and `NEXT GROUP` and a report heading that share the first
page are placed as the 1974 tables place them.  The report file is the
same under both, `RECFM=FA` and 133 bytes, but the records are not:
IKFCBL00 ejects with a blank record and prints over it, and spaces with
the line's own carriage control, where COBC370 writes blank lines.  The
paper is the same.

**A program check.**  A program that meets bad packed data abends S0C7
under IKFCBL00 with no word of where.  A COBC370 program says, in the
job log beside the abend message:

```
COBC370: PROGRAM CHECK 0C7 LINE 00012 OFFSET 0003F8
```

and the completion code is U3007 (3000 and the interruption code)
rather than S0C7.  JCL or a monitor that looks for S0C7 must look for
U3007 instead.  The compiler's `-s` option takes the line table out
and leaves a bare S0C7.

**Binary items read past their packed width.**  IKFCBL00 reads a `COMP`
item that holds more digits than its `PICTURE` differently from verb to
verb: with a `PIC S9(5) COMP` holding 1234567, its `ADD` sees 1234567
and its `MOVE` and `COMPUTE` see 34567.  COBC370 reads the full value
everywhere.  No `PIC S9(4) COMP` halfword can show the difference.

**A group moved to a numeric item.**  A `MOVE` with a group on either
side is alphanumeric: the characters go in from the left, with no
conversion.  IKFCBL00 does that for an unsigned `DISPLAY` or an edited
item, but sets the characters at the right of a signed, `COMP` or
`COMP-3` one, so that an 8-character group moved to a `PIC S9(9) COMP`
leaves its last four characters there.  COBC370 leaves the first four.
Neither is a number: to get one, move an elementary item.

**Digits in an alphanumeric item moved to a halfword.**  The sender is
an unsigned integer, and COBC370 truncates it to the receiving
`PICTURE`: `'00127384'` moved to a `PIC S9(4) COMP` is 7384.  IKFCBL00
keeps the low halfword, -3688.

**A MOVE to several items** sends the value the sender had before the
statement (II-74), so `MOVE T (I) TO I X` puts one element in both.
IKFCBL00 looks at the sender again for each receiver, by then with the
new `I`.

**ALL literals and JUSTIFIED.**  The literal is repeated from the left
to the length of the item, and JUSTIFIED does not alter that (I-81):
`ALL 'AB'` in a `PIC X(5) JUSTIFIED` is `ABABA`.  IKFCBL00 repeats it
from the right, `BABAB`.

**A literal with decimal places moved to an alphanumeric item** is
refused (II-75, rule 3c).  IKFCBL00 compiles it.

## What IKFCBL00 has that COBC370 does not

- **`COMP` items of more than nine digits.**  They need doubleword
  binary arithmetic, which S/370 does not have.  Everything else in
  COBC370 computes in packed decimal, to 18 digits; a `COMP-3` item
  does what a wide `COMP` item would.

```{.cobol .body .refuse expect="COMP wider than 9 digits"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  BIG             PIC S9(12) COMP.
       PROCEDURE DIVISION.
           STOP RUN.
```

- **A listing.**  COBC370 writes its messages, each with its line
  number, and the assembler; it has no source listing, cross-reference
  or map, and so no options to ask for them.
- **Overlays.**  Segment-numbers and `SEGMENT-LIMIT` are accepted, and an
  independent segment returns to its initial state as the standard
  requires, but every section stays resident: COBC370 writes no
  overlay structure for the linkage editor.
- **`COLLATING SEQUENCE`** on `SORT` and `MERGE` (a 1974 addition, so
  not IKFCBL00's either).

## COBOL-85

COBC370 is a COBOL-74 compiler, and refuses COBOL-85's new language with
a message that says so.  COBOL-85's scope terminators:

```{.cobol .body .refuse expect="'END-IF' is COBOL-85"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(3) VALUE 5.
       PROCEDURE DIVISION.
           IF N > 3 DISPLAY 'BIG' END-IF.
           STOP RUN.
```

its new verbs:

```{.cobol .body .refuse expect="'EVALUATE' is COBOL-85"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(3) VALUE 5.
       PROCEDURE DIVISION.
           EVALUATE N WHEN 5 DISPLAY 'FIVE' END-EVALUATE.
           STOP RUN.
```

and its inline `PERFORM`:

```{.cobol .body .refuse expect="inline PERFORM"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  I               PIC 9.
       PROCEDURE DIVISION.
           PERFORM VARYING I FROM 1 BY 1 UNTIL I > 3
               DISPLAY I
           END-PERFORM.
           STOP RUN.
```

Each of those words was an ordinary user-defined word in 1974, and a
COBOL-74 program that uses one as a data-name or paragraph-name still
compiles:

```{.cobol .body .compile}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  END-IF          PIC 9 VALUE 7.
       PROCEDURE DIVISION.
           DISPLAY END-IF.
           STOP RUN.
```
