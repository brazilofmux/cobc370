# Sorting and merging

SORT puts records in order by keys in them.  MERGE combines files that
are each in order already into one file in that order.  Both work on a
**sort file**, described with an SD in place of an FD, through which the
records pass.  The records come from files (USING) or from the program
(an INPUT PROCEDURE), and go to a file (GIVING) or to the program (an
OUTPUT PROCEDURE).

## The sort file

```
SELECT sort-file-name ASSIGN TO system-name.
...
SD  sort-file-name
    [RECORD CONTAINS [integer-1 TO] integer-2 CHARACTERS]
    [DATA {RECORD IS | RECORDS ARE} data-name ...].
01  record-description ...
```

The sort file has a SELECT with an ASSIGN clause, as any file does, but
it is never opened, and the system-name in its ASSIGN is not used.  Its
records, described after the SD, hold the keys.  An SD has no LABEL,
BLOCK or VALUE OF clause.

## SORT

```
SORT sort-file-name
    ON {ASCENDING | DESCENDING} KEY data-name-1 ...
   [ON {ASCENDING | DESCENDING} KEY data-name-2 ...] ...
    {INPUT PROCEDURE IS section-1 [THRU section-2]
    | USING file-name-1 ...}
    {OUTPUT PROCEDURE IS section-3 [THRU section-4]
    | GIVING file-name-2}
```

The keys are items in the sort file's record, the most important first.
Each is ASCENDING or DESCENDING by itself.  Keys are compared by their
kind:

| Key | Compared as |
|---|---|
| alphanumeric, alphabetic, a group | characters, in EBCDIC order |
| numeric DISPLAY | its value, with the sign in the last digit |
| COMPUTATIONAL-3 | its value |
| COMPUTATIONAL | its value, as a signed binary number |

Records whose keys are all equal come out in no defined order.  A key
with SIGN LEADING or SIGN SEPARATE is refused.  So is COLLATING
SEQUENCE, a 1974 phrase that COBC370 does not implement.

**USING** reads every record of each file named, in turn, into the
sort.  The files must not be open; SORT opens and closes them.
**GIVING** writes the sorted records to a file, which must not be open
either.  GIVING names one file only: several are COBOL-85.

### On MVS

SORT is done by the system sort, OS/360 Sort/Merge on TK5, which the
program calls, as IKFCBL00's programs do.  The sort needs these DD
statements in the step that runs the program:

```
//SORTLIB  DD DSN=SYS1.SORTLIB,DISP=SHR
//SORTWK01 DD UNIT=SYSDA,SPACE=(CYL,(1,1))
//SORTWK02 DD UNIT=SYSDA,SPACE=(CYL,(1,1))
//SORTWK03 DD UNIT=SYSDA,SPACE=(CYL,(1,1))
```

The sort writes its messages to SYSOUT, among the program's DISPLAY
lines:

```
IER000I 360S-SM-023 OS/360 Sort/Merge for MVS 3.8 Version 1.06 - ...
IER070I Control Stmts from Program Parameter List
IER070I Control Stmts  SORT FIELDS=(0011,005,ZD,D,0001,010,CH,A)
IER070I Control Stmts  RECORD TYPE=F,LENGTH=(00080)
```

The control statements are those IKFCBL00 would give for the same
SORT.  The examples in this chapter leave the sort's messages out of
their output.

IBM's special register **SORT-RETURN**, `PIC S9(4) COMP`, holds the
sort's return code after SORT: 0 when the sort worked, and not 0
when it failed.  A value that the program moves to it does not stop the sort,
as it does not under IKFCBL00.  **SORT-FILE-SIZE**, `PIC S9(8) COMP`,
when set greater than zero before SORT, tells the sort roughly how many
records to expect.  The sort refuses records too short for its work
files: a 14-byte record fails with IER059A.

```{.cobol .body .compile .run dd="SORTED SYSOUT=Z;SORTLIB DSN=SYS1.SORTLIB,DISP=SHR;SORTWK01 UNIT=SYSDA,SPACE=(CYL,(1,1));SORTWK02 UNIT=SYSDA,SPACE=(CYL,(1,1));SORTWK03 UNIT=SYSDA,SPACE=(CYL,(1,1))"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT SORT-FILE ASSIGN TO UT-S-SORTWK01.
           SELECT CARDS ASSIGN TO UT-S-SYSIN.
           SELECT SORTED ASSIGN TO UT-S-SORTED.
       DATA DIVISION.
       FILE SECTION.
       SD  SORT-FILE.
       01  SORT-RECORD.
           05  SORT-NAME       PIC X(10).
           05  SORT-AMOUNT     PIC 9(5).
           05  FILLER          PIC X(65).
       FD  CARDS.
       01  CARD                PIC X(80).
       FD  SORTED.
       01  SORTED-LINE         PIC X(80).
       WORKING-STORAGE SECTION.
       01  SORT-RC             PIC S9(4).
       PROCEDURE DIVISION.
           SORT SORT-FILE ON DESCENDING KEY SORT-AMOUNT
                          ON ASCENDING KEY SORT-NAME
               USING CARDS GIVING SORTED.
           MOVE SORT-RETURN TO SORT-RC.
           DISPLAY 'SORT-RETURN ' SORT-RC.
           STOP RUN.
```

```{.input}
SMITH     00300
JONES     01200
BROWN     00300
ADAMS     00050
```

```{.output}
SORT-RETURN 000{

JONES     01200
BROWN     00300
SMITH     00300
ADAMS     00050
```

SORT-RETURN is moved to a DISPLAY item first, since IKFCBL00 does not
let a special register be DISPLAYed (IKF3028I); its zero shows with the
sign in the last digit, as `{` (section 4.4).  The sorted records
follow, in the print of the SORTED DD.

## Input and output procedures

```
RELEASE sort-record-name [FROM identifier]
RETURN sort-file-name RECORD [INTO identifier]
    AT END statement ...
```

An **INPUT PROCEDURE** is one or more sections that the SORT performs
to get its records.  Each RELEASE in it hands the sort one record, from
the sort file's record area, or from identifier with FROM.  When the
procedure ends, the sort sorts.

An **OUTPUT PROCEDURE** is one or more sections that the SORT then
performs to take the records back.  Each RETURN makes the next record
in order the current one, in the sort file's record area, and also in
identifier with INTO.  After the last record, RETURN runs its AT END
statements.

An output procedure need not take every record.  When it ends, the sort
ends with it, and the records left are dropped.  A program compiled by
IKFCBL00 abends there with the sort's U0047.

The rules for the procedures are the standard's:

- RELEASE is used only in an input procedure, and RETURN only in an
  output procedure, each for its own SORT.
- The procedures are entered only by their SORT, and are not left by
  GO TO; they may PERFORM other procedures.  COBC370 does not check
  this.
- A procedure contains no SORT or MERGE.

```{.cobol .body .compile .run dd="SORTLIB DSN=SYS1.SORTLIB,DISP=SHR;SORTWK01 UNIT=SYSDA,SPACE=(CYL,(1,1));SORTWK02 UNIT=SYSDA,SPACE=(CYL,(1,1));SORTWK03 UNIT=SYSDA,SPACE=(CYL,(1,1))"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT SORT-FILE ASSIGN TO UT-S-SORTWK01.
       DATA DIVISION.
       FILE SECTION.
       SD  SORT-FILE.
       01  SORT-RECORD.
           05  SORT-DEPT       PIC XX.
           05  SORT-AMOUNT     PIC S9(5)V99 COMP-3.
           05  FILLER          PIC X(20).
       WORKING-STORAGE SECTION.
       01  CARD.
           05  CARD-DEPT       PIC XX.
           05  FILLER          PIC X.
           05  CARD-AMOUNT     PIC 9(5)V99.
           05  FILLER          PIC X(70).
       01  END-SWITCH          PIC X VALUE 'N'.
       01  LAST-DEPT           PIC XX VALUE SPACES.
       01  DEPT-TOTAL          PIC S9(7)V99 VALUE 0.
       01  SHOW-TOTAL          PIC Z(6)9.99.
       PROCEDURE DIVISION.
       MAIN-LINE SECTION.
       START-UP.
           SORT SORT-FILE ON ASCENDING KEY SORT-DEPT
               INPUT PROCEDURE IS TAKE-CARDS
               OUTPUT PROCEDURE IS TOTAL-BY-DEPT.
           STOP RUN.
       TAKE-CARDS SECTION.
       READ-CARD.
           MOVE HIGH-VALUES TO CARD.
           ACCEPT CARD.
           IF CARD = HIGH-VALUES GO TO TAKE-CARDS-END.
           IF CARD-AMOUNT NOT = ZERO
               MOVE SPACES TO SORT-RECORD
               MOVE CARD-DEPT TO SORT-DEPT
               MOVE CARD-AMOUNT TO SORT-AMOUNT
               RELEASE SORT-RECORD.
           GO TO READ-CARD.
       TAKE-CARDS-END.
           EXIT.
       TOTAL-BY-DEPT SECTION.
       NEXT-RECORD.
           RETURN SORT-FILE AT END MOVE 'Y' TO END-SWITCH.
           IF END-SWITCH = 'Y' OR SORT-DEPT NOT = LAST-DEPT
               PERFORM SHOW-DEPT.
           IF END-SWITCH = 'N'
               MOVE SORT-DEPT TO LAST-DEPT
               ADD SORT-AMOUNT TO DEPT-TOTAL
               GO TO NEXT-RECORD.
           GO TO TOTAL-BY-DEPT-END.
       SHOW-DEPT.
           IF LAST-DEPT NOT = SPACES
               MOVE DEPT-TOTAL TO SHOW-TOTAL
               DISPLAY 'DEPT ' LAST-DEPT SHOW-TOTAL.
           MOVE 0 TO DEPT-TOTAL.
       TOTAL-BY-DEPT-END.
           EXIT.
```

```{.input}
B2 0001250
A1 0010000
B2 0000000
A1 0002550
C3 0000099
```

```{.output}
DEPT A1    125.50
DEPT B2     12.50
DEPT C3      0.99
```

The input procedure reads SYSIN with ACCEPT, which leaves its item as
it was once the cards run out (section 6.6), and leaves out the card
with no amount.

## MERGE

```
MERGE sort-file-name
    ON {ASCENDING | DESCENDING} KEY data-name-1 ...
   [ON {ASCENDING | DESCENDING} KEY data-name-2 ...] ...
    USING file-name-1 file-name-2 ...
    {OUTPUT PROCEDURE IS section-1 [THRU section-2]
    | GIVING file-name-3}
```

MERGE takes two to sixteen USING files, each already in order by the
keys, and gives their records in that order.  Where records from
different files have equal keys, those from the file named first in
USING come first.  MERGE has no input procedure; its output procedure
uses RETURN as SORT's does.

The system sort on MVS 3.8 will merge only when it is started from
JCL, so COBC370 does the merge itself, in the program.  A MERGE needs
no SORTLIB or SORTWK DD statements, and SORT-RETURN is zero after it.
IKFCBL00 has no MERGE; it is a 1974 statement.

```{.cobol .body .compile .run dd="EAST UNIT=SYSDA,SPACE=(TRK,(1,1));WEST UNIT=SYSDA,SPACE=(TRK,(1,1))"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT MERGE-FILE ASSIGN TO UT-S-MERGEWK.
           SELECT EAST-FILE ASSIGN TO UT-S-EAST.
           SELECT WEST-FILE ASSIGN TO UT-S-WEST.
       DATA DIVISION.
       FILE SECTION.
       SD  MERGE-FILE.
       01  MERGE-RECORD.
           05  MERGE-DATE      PIC 9(6).
           05  MERGE-TEXT      PIC X(14).
       FD  EAST-FILE.
       01  EAST-RECORD         PIC X(20).
       FD  WEST-FILE.
       01  WEST-RECORD         PIC X(20).
       WORKING-STORAGE SECTION.
       01  END-SWITCH          PIC X VALUE 'N'.
       PROCEDURE DIVISION.
       MAIN-LINE SECTION.
       START-UP.
           OPEN OUTPUT EAST-FILE WEST-FILE.
           MOVE '761001EAST FIRST' TO EAST-RECORD.
           WRITE EAST-RECORD.
           MOVE '761115EAST SECOND' TO EAST-RECORD.
           WRITE EAST-RECORD.
           MOVE '761015WEST FIRST' TO WEST-RECORD.
           WRITE WEST-RECORD.
           MOVE '761115WEST SECOND' TO WEST-RECORD.
           WRITE WEST-RECORD.
           CLOSE EAST-FILE WEST-FILE.
           MERGE MERGE-FILE ON ASCENDING KEY MERGE-DATE
               USING EAST-FILE WEST-FILE
               OUTPUT PROCEDURE IS SHOW-ALL.
           STOP RUN.
       SHOW-ALL SECTION.
       SHOW-ONE.
           RETURN MERGE-FILE AT END MOVE 'Y' TO END-SWITCH.
           IF END-SWITCH = 'N'
               DISPLAY MERGE-RECORD
               GO TO SHOW-ONE.
```

```{.output}
761001EAST FIRST
761015WEST FIRST
761115EAST SECOND
761115WEST SECOND
```
