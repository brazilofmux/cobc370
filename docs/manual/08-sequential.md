# Sequential files

A sequential file is read from its first record to its last, and written
by adding records at its end.  On MVS this is a data set read and
written through QSAM: a card deck, a tape, a disk data set, a printer's
SYSOUT.  This chapter covers the SELECT entry and the FD for such a
file, and the statements that use it.  Chapter 9 covers relative and
indexed files, and chapter 10 covers sort files.

## The SELECT entry

```
SELECT [OPTIONAL] file-name ASSIGN TO system-name
    [RESERVE integer {AREA | AREAS}]
    [ORGANIZATION IS SEQUENTIAL]
    [ACCESS MODE IS SEQUENTIAL]
    [FILE STATUS IS data-name].
```

**The system-name** says which DD statement the file is and how it is
reached.  The ddname is the part after the last hyphen:

| System-name | The file is |
|---|---|
| `UT-S-ddname`, `UR-S-ddname`, any `class-S-ddname` | a QSAM data set, on DD ddname |
| `ddname`, or `AS-ddname` | a VSAM entry-sequenced data set (ESDS), on DD ddname |

The device class in front, `UT` or `UR`, is IBM's and changes nothing
here.  A bare name means VSAM, as it does for IBM's later compilers, so
a sequential file on an ordinary data set must be written with the
class.  The ESDS is a cluster defined with IDCAMS beforehand (chapter 9
shows how).  It is read, written and rewritten with the same statements
as a QSAM file.  The ddname is up to 8 characters.

**OPTIONAL** is for an input file that may not be there.  When its DD
statement is missing, or is DD DUMMY, OPEN succeeds and the first READ
finds the end of the file.

**RESERVE** gives the number of buffers, the DCB's BUFNO.  Without it,
QSAM chooses.  **ORGANIZATION** and **ACCESS** may be left out, as
SEQUENTIAL is the default for both.

**FILE STATUS** names a two-character item that every OPEN, CLOSE, READ
and WRITE on the file sets.  For a QSAM file it is one of these:

| Status | Meaning |
|---|---|
| `00` | the statement succeeded |
| `10` | READ found the end of the file |
| `30` | the file could not be opened: its DD statement is missing, or OPEN failed |

FILE STATUS is a 1974 clause, and IKFCBL00 refuses it.  Without FILE
STATUS and without a USE procedure, a failed OPEN ends the program with
the message `COBC370: OPEN FAILED, DD ddname` and abend U0035.  QSAM's
own errors stop the program as they do any program on MVS: an output
data set that runs out of space ends with B37, D37 or E37, and an I/O
error ends with 001.

## The FD

```
FD file-name
    [BLOCK CONTAINS [integer-1 TO] integer-2 {RECORDS | CHARACTERS}]
    [RECORD CONTAINS [integer-3 TO] integer-4 CHARACTERS]
    [LABEL {RECORD IS | RECORDS ARE} {STANDARD | OMITTED}]
    [VALUE OF implementor-name IS literal ...]
    [DATA {RECORD IS | RECORDS ARE} data-name ...]
    [LINAGE IS integer LINES ...]
    [RECORDING MODE IS {F | V}]
    [CODE-SET IS alphabet-name].
01  record-description ...
```

The record descriptions that follow the FD are the file's records.
When there are several, they all describe the same area, as if each one
after the first REDEFINED it.  The area holds the current record only:
it is filled by READ, and after a WRITE its contents are no longer
defined.

The data set's attributes are the DCB's, put together as MVS always
does: first from the program, then from the DD statement, then from the
data set's label.  What the FD gives, the DD and the label cannot
change.

- **RECORD CONTAINS** and the record descriptions give the record
  length, LRECL.  If the descriptions are of different lengths, or
  RECORD CONTAINS gives a range, the file has variable-length records,
  RECFM=V.  Each record written is as long as the description WRITE
  names.  Otherwise the records are fixed, RECFM=F.
- **RECORDING MODE**, IBM's clause, says F or V outright.  U and S are
  refused.
- **BLOCK CONTAINS** gives the block size.  `BLOCK CONTAINS 0 RECORDS`
  leaves it to the DD statement or the label.  Without the clause, an
  output file is written one record to a block, while an input file is
  read with whatever blocking its label gives.

Where IKFCBL00 makes these choices differently, the differences are
recorded in docs/COBOL74-CONFORMANCE.md.  The one to know: IKFCBL00,
given no BLOCK CONTAINS, reads a file as unblocked and abends on a
blocked one (S001 or S002).  COBC370 reads it as its label says.
`BLOCK CONTAINS 0 RECORDS` works with both.

LABEL RECORDS, VALUE OF and DATA RECORDS are accepted and change
nothing: the DD statement says what labels a data set has.  CODE-SET
must name an alphabet-name for NATIVE or EBCDIC (section 3.3).  LINAGE
is described below.

## OPEN and CLOSE

```
OPEN {INPUT file-name [REVERSED | WITH NO REWIND] ...
    | OUTPUT file-name [WITH NO REWIND] ...
    | I-O file-name ...
    | EXTEND file-name ...} ...
CLOSE file-name [{REEL | UNIT} | WITH {NO REWIND | LOCK}] ...
```

| Mode | The file is | Allowed |
|---|---|---|
| INPUT | read from its first record | READ |
| OUTPUT | written from the start, replacing what it held | WRITE |
| I-O | read, with each record read able to be rewritten | READ, REWRITE |
| EXTEND | written after its last record | WRITE |

A file is opened before any other statement uses it, and closed before
it is opened again.  A
sequential file opened I-O is read and rewritten, never written.  For a
QSAM file, I-O is QSAM's update mode, and the data set must be on disk.

A QSAM file that a program opens I-O may not be opened INPUT, OUTPUT
or EXTEND anywhere in the same program; the other three modes may share
a file.  REVERSED, NO REWIND, REEL and UNIT are for tape.  LOCK is
accepted, and changes nothing.

## READ

```
READ file-name RECORD [INTO identifier]
    [AT END statement ...]
```

READ makes the next record of the file the current one, in the
record area.  **INTO** also moves the record to identifier, under the
MOVE rules for a group.  When there is no next record, the AT END
statements run, the file status is `10`, and the record area is left as
it was.  With no AT END, a USE procedure for the file runs instead; with
neither, control goes on to the next statement, and only the file status
says the end was reached.  A READ after the end has been reached is not
allowed.  `READ ... NEXT` on a sequential file is COBOL-85, and is
refused; NEXT belongs to relative and indexed files (chapter 9).

## WRITE

```
WRITE record-name [FROM identifier]
    [{BEFORE | AFTER} ADVANCING
        {integer [LINE | LINES] | identifier [LINE | LINES]
        | PAGE | mnemonic-name}]
    [AT {END-OF-PAGE | EOP} statement ...]
```

WRITE adds the record named to the end of the file.  **FROM** first
moves identifier to the record.  WRITE names a record, where READ names
a file.

Here a program writes a work data set, then reads it back:

```{.cobol .body .compile .run dd="WORK UNIT=SYSDA,SPACE=(TRK,(1,1))"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT WORK-FILE ASSIGN TO UT-S-WORK
               FILE STATUS IS WORK-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  WORK-FILE
           BLOCK CONTAINS 10 RECORDS
           RECORD CONTAINS 20 CHARACTERS
           LABEL RECORDS ARE STANDARD.
       01  WORK-RECORD.
           05  WORK-KEY        PIC 9(4).
           05  WORK-TEXT       PIC X(16).
       WORKING-STORAGE SECTION.
       01  WORK-STATUS         PIC XX.
       01  N                   PIC 9(4).
       01  END-SWITCH          PIC X VALUE 'N'.
           88  NO-MORE         VALUE 'Y'.
       PROCEDURE DIVISION.
           OPEN OUTPUT WORK-FILE.
           PERFORM WRITE-ONE VARYING N FROM 1 BY 1 UNTIL N > 3.
           CLOSE WORK-FILE.
           OPEN INPUT WORK-FILE.
           READ WORK-FILE AT END MOVE 'Y' TO END-SWITCH.
           PERFORM SHOW-ONE UNTIL NO-MORE.
           DISPLAY 'STATUS ' WORK-STATUS.
           CLOSE WORK-FILE.
           STOP RUN.
       WRITE-ONE.
           MOVE N TO WORK-KEY.
           MOVE 'RECORD NUMBER' TO WORK-TEXT.
           WRITE WORK-RECORD.
       SHOW-ONE.
           DISPLAY WORK-RECORD.
           READ WORK-FILE AT END MOVE 'Y' TO END-SWITCH.
```

```{.output}
0001RECORD NUMBER
0002RECORD NUMBER
0003RECORD NUMBER
STATUS 10
```

### Printing

**ADVANCING** makes the file a print file.  AFTER spaces the paper
before the line is printed, and BEFORE spaces it after.  The paper moves
the number of lines given, or to the next page with PAGE, or to a
channel of the carriage tape with a mnemonic-name for C01 to C12
(section 3.3).

The carriage control character is the **first byte of the record**,
as it is with IKFCBL00.  The program leaves that byte free, usually
with `FILLER PIC X` at the head of the print line, and WRITE fills it
in.  The data set is RECFM=FBM with the record's own length: the M is
for machine control codes, which IKFCBL00 writes too.  A WRITE without
ADVANCING on a print file is `BEFORE 1`.  The singular `1 LINE` is the
1974 standard's; IKFCBL00 takes only `LINES` (IKF4003I).

```{.cobol .body .compile .run dd="PRINTER SYSOUT=Z"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT PRINT-FILE ASSIGN TO UT-S-PRINTER.
       DATA DIVISION.
       FILE SECTION.
       FD  PRINT-FILE.
       01  PRINT-LINE.
           05  FILLER          PIC X.
           05  PRINT-TEXT      PIC X(40).
       PROCEDURE DIVISION.
           OPEN OUTPUT PRINT-FILE.
           MOVE 'FIRST LINE' TO PRINT-TEXT.
           WRITE PRINT-LINE AFTER ADVANCING 1.
           MOVE 'TWO LINES DOWN' TO PRINT-TEXT.
           WRITE PRINT-LINE AFTER ADVANCING 2 LINES.
           MOVE 'NEXT LINE' TO PRINT-TEXT.
           WRITE PRINT-LINE AFTER ADVANCING 1 LINES.
           CLOSE PRINT-FILE.
           STOP RUN.
```

```{.output}
FIRST LINE

TWO LINES DOWN
NEXT LINE
```

### LINAGE

```
LINAGE IS {integer-1 | data-name-1} LINES
    [WITH FOOTING AT {integer-2 | data-name-2}]
    [LINES AT TOP {integer-3 | data-name-3}]
    [LINES AT BOTTOM {integer-4 | data-name-4}]
```

LINAGE, in the FD, gives a print file a logical page.  The page has
integer-3 blank lines at the top, a body of integer-1 lines, and
integer-4 blank lines at the bottom.  The special register
**LINAGE-COUNTER**, four digits here, is the line of the body that the
last WRITE reached.  OPEN sets it to 1, so the first `AFTER ADVANCING 1`
writes on line 2.  A program with more than one LINAGE file says
LINAGE-COUNTER OF file-name.

- A WRITE that reaches the footing area, the lines from integer-2 to
  the end of the body, runs the **END-OF-PAGE** statements after it
  has written its line.
- A WRITE that would go past the body's last line is a **page
  overflow**.  It goes to the first line of the next page's body
  instead, and it also runs the END-OF-PAGE statements, after the line
  is written (rule 11 on IV-36 of the 1974 standard).
- ADVANCING PAGE goes to the first line of the next page's body.  It is
  not a page overflow, and it does not run END-OF-PAGE.

A data-name is an unsigned integer item, and may be in Working-Storage.
Its value at OPEN is for the first page, and its value when a WRITE goes
to a new page is for that page, so a program can change the size of a
page before it begins.  IKFCBL00 has no LINAGE; it is a 1974 clause.

```{.cobol .body .compile .run dd="PRINTER SYSOUT=Z"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT PRINT-FILE ASSIGN TO UT-S-PRINTER.
       DATA DIVISION.
       FILE SECTION.
       FD  PRINT-FILE
           LINAGE IS 4 LINES WITH FOOTING AT 3.
       01  PRINT-LINE.
           05  FILLER          PIC X.
           05  PRINT-TEXT      PIC X(20).
       WORKING-STORAGE SECTION.
       01  N                   PIC 9.
       PROCEDURE DIVISION.
           OPEN OUTPUT PRINT-FILE.
           PERFORM PRINT-ONE VARYING N FROM 1 BY 1 UNTIL N > 5.
           CLOSE PRINT-FILE.
           STOP RUN.
       PRINT-ONE.
           MOVE SPACES TO PRINT-TEXT.
           STRING 'LINE ' N DELIMITED BY SIZE INTO PRINT-TEXT.
           WRITE PRINT-LINE AFTER ADVANCING 1 LINE
               AT END-OF-PAGE DISPLAY 'END OF PAGE AFTER ' N
                                  ' AT ' LINAGE-COUNTER.
```

```{.output}
END OF PAGE AFTER 2 AT 0003
END OF PAGE AFTER 3 AT 0004
END OF PAGE AFTER 4 AT 0001


LINE 1
LINE 2
LINE 3
LINE 4
LINE 5
```

LINE 1 is on the body's second line, with a blank line above it.  LINE
2 and LINE 3 reach the footing, and LINE 4, the page overflow, begins a
new page; the print above does not show where pages break.

## REWRITE, EXTEND and variable-length records

```
REWRITE record-name [FROM identifier]
```

REWRITE replaces the record that the last READ made current, in a
file opened I-O.  The new record is as long as the one it replaces.
EXTEND opens a file to add records after its last one.  Since a QSAM
file opened I-O may not be opened any other way, the program below
updates its work data set through a second SELECT for the same DD.

```{.cobol .body .compile .run dd="WORK UNIT=SYSDA,SPACE=(TRK,(1,1))"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT WORK-FILE ASSIGN TO UT-S-WORK.
           SELECT UPDATE-FILE ASSIGN TO UT-S-WORK.
       DATA DIVISION.
       FILE SECTION.
       FD  WORK-FILE
           RECORD CONTAINS 6 TO 12 CHARACTERS.
       01  SHORT-RECORD        PIC X(6).
       01  LONG-RECORD         PIC X(12).
       FD  UPDATE-FILE
           RECORD CONTAINS 6 TO 12 CHARACTERS.
       01  UPDATE-RECORD       PIC X(12).
       PROCEDURE DIVISION.
           OPEN OUTPUT WORK-FILE.
           MOVE 'SHORT1' TO SHORT-RECORD.
           WRITE SHORT-RECORD.
           MOVE 'LONG RECORD2' TO LONG-RECORD.
           WRITE LONG-RECORD.
           CLOSE WORK-FILE.
           OPEN EXTEND WORK-FILE.
           MOVE 'SHORT3' TO SHORT-RECORD.
           WRITE SHORT-RECORD.
           CLOSE WORK-FILE.
           OPEN I-O UPDATE-FILE.
           READ UPDATE-FILE.
           READ UPDATE-FILE.
           MOVE 'CHANGED  NO2' TO UPDATE-RECORD.
           REWRITE UPDATE-RECORD.
           CLOSE UPDATE-FILE.
           OPEN INPUT WORK-FILE.
           PERFORM SHOW-ONE 3 TIMES.
           CLOSE WORK-FILE.
           STOP RUN.
       SHOW-ONE.
           MOVE SPACES TO LONG-RECORD.
           READ WORK-FILE.
           DISPLAY '[' LONG-RECORD ']'.
```

```{.output}
[SHORT1      ]
[CHANGED  NO2]
[SHORT3      ]
```

## USE procedures

```
PROCEDURE DIVISION.
DECLARATIVES.
section-name SECTION.
    USE AFTER STANDARD {EXCEPTION | ERROR} PROCEDURE
        ON {file-name ... | INPUT | OUTPUT | I-O | EXTEND}.
paragraph ...
END DECLARATIVES.
```

A USE procedure runs when a statement on its files fails: an OPEN that
could not be done, or a READ at the end of the file when the READ has
no AT END.  After the procedure, control returns to the statement after
the one that failed.  The file status, if there is one, says what
happened.  A USE procedure names files, or all the files opened in one
mode.  It may not refer to anything outside the declaratives, except
through PERFORM.

```{.cobol .body .compile .run}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT MASTER ASSIGN TO UT-S-MASTER
               FILE STATUS IS MASTER-STATUS.
       DATA DIVISION.
       FILE SECTION.
       FD  MASTER.
       01  MASTER-RECORD       PIC X(80).
       WORKING-STORAGE SECTION.
       01  MASTER-STATUS       PIC XX.
       PROCEDURE DIVISION.
       DECLARATIVES.
       MASTER-ERROR SECTION.
           USE AFTER STANDARD ERROR PROCEDURE ON MASTER.
       REPORT-IT.
           DISPLAY 'MASTER FILE ERROR, STATUS ' MASTER-STATUS.
       END DECLARATIVES.
       MAIN-LINE SECTION.
       START-UP.
           OPEN INPUT MASTER.
           DISPLAY 'AFTER OPEN'.
           STOP RUN.
```

```{.output}
MASTER FILE ERROR, STATUS 30
AFTER OPEN
```

The run has no DD statement for MASTER.
