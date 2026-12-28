# The Report Writer

The Report Writer prints a report from a description of its lines.  The
program describes each kind of line, called a **report group**, in the
REPORT SECTION: where it goes on the page, and what is in it.  In the
Procedure Division, the program then only says when a report starts and
ends, and gives it one detail line at a time.  The Report Writer fills
in the page headings and footings, the page numbers, the control breaks
and their totals.

## The report file

```
FD  file-name
    [LABEL RECORDS ARE {STANDARD | OMITTED}]
    {REPORT IS | REPORTS ARE} report-name ...
```

The report is written to a sequential file, named in a SELECT as any
other is, whose FD names the reports written on it instead of
describing records.  The program opens the file OUTPUT before the
report starts and closes it after.  Its records are 133 bytes, the
carriage control and 132 print positions, `RECFM=FA`, as IKFCBL00's
are.  A `SYSOUT=` DD prints it.

## The RD entry

```
RD  report-name
    [CODE literal]
    [{CONTROL IS | CONTROLS ARE} {FINAL | data-name-1 ...}
                                 | FINAL data-name-1 ...]
    [PAGE [LIMIT IS | LIMITS ARE] integer-1 [LINE | LINES]
        [HEADING integer-2]
        [FIRST DETAIL integer-3]
        [LAST DETAIL integer-4]
        [FOOTING integer-5]].
```

**PAGE** gives the page's size in lines and where its parts go:

| Phrase | Is the line number of | When left out |
|---|---|---|
| LIMIT | the last line on the page | (required) |
| HEADING | the first line a heading may use | 1 |
| FIRST DETAIL | the first line a detail or control group may use | the HEADING value |
| LAST DETAIL | the last line a detail or control heading may use | the FOOTING value, or LIMIT |
| FOOTING | the last line a control footing may use | the LAST DETAIL value, or LIMIT |

Page footings go below FOOTING and page headings above FIRST DETAIL.
Without PAGE, the report is one page as long as it needs to be.

**CONTROL** names the **controls**, from the most major to the most
minor.  FINAL, if given, is the most major: it breaks only at the start
and end of the report.  The other controls are data items, outside the
REPORT SECTION, whose values the Report Writer watches.  When one
changes between two GENERATE statements, there is a **control break**
at that level.

**CODE** puts the literal, two characters, at the front of every line
of the report, before the print positions.  It is meant for a file that
carries several reports, to be separated later.

Each report has two special registers.  **PAGE-COUNTER** is the page
number, from 1.  **LINE-COUNTER** is the line last printed on the
page, or, as a SOURCE, the line the item is on.  When a file has several reports, they are qualified as
`PAGE-COUNTER IN report-name`.  A program may read them, and may set
PAGE-COUNTER.

## Report groups

```
01  [data-name-1]
    TYPE IS {REPORT HEADING | RH
            | PAGE HEADING | PH
            | CONTROL HEADING | CH {data-name-2 | FINAL}
            | DETAIL | DE
            | CONTROL FOOTING | CF {data-name-2 | FINAL}
            | PAGE FOOTING | PF
            | REPORT FOOTING | RF}
    [LINE NUMBER IS {integer-1 [ON NEXT PAGE] | PLUS integer-2}]
    [NEXT GROUP IS {integer-3 | PLUS integer-4 | NEXT PAGE}]
    [USAGE IS DISPLAY].
```

Each 01 under the RD is a report group, printed as a unit:

| TYPE | Printed |
|---|---|
| REPORT HEADING | once, at the start of the report |
| PAGE HEADING | at the top of each page |
| CONTROL HEADING | at the start of each value of its control |
| DETAIL | by each GENERATE of its name |
| CONTROL FOOTING | at the end of each value of its control |
| PAGE FOOTING | at the bottom of each page |
| REPORT FOOTING | once, at the end of the report |

A report has at most one group of each type except DETAIL, and one
control heading and one control footing for each control.  A group
needs a name only if a GENERATE or a USE names it, or a SUM refers to
one of its counters.

**LINE** places the group's first line: an integer is a line number on
the page, `PLUS n` is n lines below the line printed last, and `ON NEXT
PAGE` starts a new page first.  When a detail or control group doesn't
fit between FIRST DETAIL and its last line, the Report Writer ends the
page with its page footing, starts a new one with its page heading, and
prints the group there.

**NEXT GROUP** places the group after this one: at a line number, `PLUS
n` lines below this group's last line, or on the next page.  A control
footing's NEXT GROUP is used only when the break is at that footing's
own level.

A group of several lines has a LINE clause on each line, as a level 05
entry, and the printable items below each line.  A group of one line
may put the LINE clause on the 01 and the items directly under it.

### Printable items

```
nn  [data-name-1]
    [COLUMN NUMBER IS integer-1]
    PICTURE IS character-string
    {SOURCE IS identifier-1
    | VALUE IS literal
    | {SUM identifier-2 ... [UPON data-name-2 ...]} ...
          [RESET ON {data-name-3 | FINAL}]}
    [GROUP INDICATE]
    [JUSTIFIED RIGHT]
    [BLANK WHEN ZERO].
```

An item with a COLUMN clause is printed, starting at that position; one
without it is not printed, but may still be a SUM counter.  The items of
a line go in ascending COLUMN order, may not overlap, and end by column
132.  Each item gets its value as the group is printed:

- **SOURCE** moves the identifier to it, by the rules of MOVE.  A
  control footing sees the controls' values from before the break,
  the ones its lines are about.
- **VALUE** is a constant: a nonnumeric literal, or a figurative
  constant such as SPACES or `ALL '-'`, which fills the item.  In a
  numeric or numeric edited item, ZERO is the number zero, moved by the
  rules of MOVE as IKFCBL00 does it: `PIC ZZ9 VALUE ZERO` prints `  0`,
  `PIC $$9.99` prints ` $0.00`, and `PIC ZZZ` prints spaces.  SPACE
  there is a caution, and zero is used.
- **SUM** makes the item a counter, which adds the identifiers.  In a
  control footing, a counter is added to as each detail is generated
  and printed when the footing is, then set to zero; a SUM of another
  footing's counter carries a total up to a more major level.  `UPON
  data-name` adds only when that detail is generated.  An item may have
  several SUM clauses, each with its own UPON, for its one counter.  `RESET ON`
  zeroes it at a more major break instead.  The program can read a
  counter by its name.

**GROUP INDICATE**, in a detail group, prints the item only on the
first detail of the report, of a page, and after a control break, and
spaces elsewhere.

## INITIATE, GENERATE, TERMINATE

```
INITIATE report-name ...
GENERATE {data-name | report-name}
TERMINATE report-name ...
```

**INITIATE** starts a report: it sets PAGE-COUNTER to 1, LINE-COUNTER
to 0 and the SUM counters to zero.  Nothing is printed yet.

**GENERATE data-name** prints a detail group.  On the first GENERATE
the Report Writer prints the report heading, the first page heading and
the control headings, from FINAL down.  On the others it first looks
for a control break, and on a break prints the control footings from
the most minor to the level of the break, then the control headings
from that level down.  Then it adds the detail's SUM operands to the
counters and prints the detail, starting a new page if it doesn't fit.

**GENERATE report-name** does all of that without printing a detail:
it makes a **summary report**, where only the headings and footings
print.  The SUM counters still add, as though a detail had been
printed.  IKFCBL00's Report Writer, which is the 1968 one, leaves them
at zero here.

**TERMINATE** ends a report: it prints the control footings from the
most minor to FINAL, the last page footing and the report footing.  A
report that had no GENERATE prints nothing.

## USE BEFORE REPORTING

```
USE BEFORE REPORTING data-name.
```

A declarative section with this USE runs just before the named report
group is printed, which is not a DETAIL group.  In it, the statement
**SUPPRESS PRINTING** keeps the group from being printed this time.
SUPPRESS is a 1974 statement, and IKFCBL00 does not have it.  The
group's SUM counters are reset as though it had printed.

## An example

The listing below has a page heading, a control heading and footing for
each department, and a final total.  It generates a detail for each
card in SYSIN.

```{.cobol .body .compile .run dd="REPORT SYSOUT=Z"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT REPORT-FILE ASSIGN TO UT-S-REPORT.
       DATA DIVISION.
       FILE SECTION.
       FD  REPORT-FILE
           LABEL RECORDS ARE OMITTED
           REPORT IS PAY-REPORT.
       WORKING-STORAGE SECTION.
       01  CARD.
           05  DEPT            PIC XX.
           05  FILLER          PIC X.
           05  EMPLOYEE        PIC X(10).
           05  PAY             PIC 9(4)V99.
           05  FILLER          PIC X(61).
       REPORT SECTION.
       RD  PAY-REPORT
           CONTROLS ARE FINAL DEPT
           PAGE LIMIT IS 30 LINES
           HEADING 1
           FIRST DETAIL 4
           LAST DETAIL 24
           FOOTING 26.
       01  TYPE PAGE HEADING.
           05  LINE 1.
               10  COLUMN 1    PIC X(12) VALUE 'PAY BY DEPT'.
               10  COLUMN 24   PIC X(5)  VALUE 'PAGE'.
               10  COLUMN 29   PIC Z9    SOURCE PAGE-COUNTER.
           05  LINE 2.
               10  COLUMN 1    PIC X(30) VALUE ALL '-'.
       01  TYPE CONTROL HEADING DEPT LINE PLUS 1.
           05  COLUMN 1        PIC X(5)  VALUE 'DEPT'.
           05  COLUMN 6        PIC XX    SOURCE DEPT.
       01  PAY-LINE TYPE DETAIL LINE PLUS 1.
           05  COLUMN 3        PIC X(10) SOURCE EMPLOYEE.
           05  COLUMN 20       PIC Z,ZZ9.99 SOURCE PAY.
       01  DEPT-END TYPE CONTROL FOOTING DEPT
               LINE PLUS 1 NEXT GROUP PLUS 1.
           05  COLUMN 3        PIC X(6)  VALUE 'TOTAL'.
           05  COLUMN 9        PIC XX    SOURCE DEPT.
           05  DEPT-TOTAL COLUMN 19 PIC ZZ,ZZ9.99 SUM PAY.
       01  TYPE CONTROL FOOTING FINAL LINE PLUS 1.
           05  COLUMN 3        PIC X(10) VALUE 'ALL DEPTS'.
           05  COLUMN 19       PIC ZZ,ZZ9.99 SUM DEPT-TOTAL.
       PROCEDURE DIVISION.
       START-UP.
           OPEN OUTPUT REPORT-FILE.
           INITIATE PAY-REPORT.
       NEXT-CARD.
           MOVE HIGH-VALUES TO CARD.
           ACCEPT CARD.
           IF CARD NOT = HIGH-VALUES
               GENERATE PAY-LINE
               GO TO NEXT-CARD.
           TERMINATE PAY-REPORT.
           CLOSE REPORT-FILE.
           STOP RUN.
```

```{.input}
A1 ADAMS     100000
A1 BAKER     025050
B2 CLARK     200000
```

```{.output}
PAY BY DEPT            PAGE  1
------------------------------

DEPT A1
  ADAMS            1,000.00
  BAKER              250.50
  TOTAL A1         1,250.50

DEPT B2
  CLARK            2,000.00
  TOTAL B2         2,000.00
  ALL DEPTS        3,250.50
```

The control footing for a department shows the department that ended,
not the next one.  Its NEXT GROUP PLUS 1 leaves a blank line after A1,
where the break is at DEPT, but not after B2: TERMINATE's break is at
FINAL, more major than DEPT, so that NEXT GROUP is not used.

## Pages, GROUP INDICATE and SUPPRESS

The next report has pages of nine lines: a page heading, details on
lines 3 to 6, and a page footing on line 8.  The department is printed
only on the first detail of each department and of each page.  A
department with one employee gets no count line: USE BEFORE REPORTING
suppresses it.  The count is a SUM counter, which adds ONE for each
detail and is set to zero after each footing, printed or not.  The
procedure reads it by name.  A USE procedure runs before the group's
SOURCE items are moved, so a value it moves to a SOURCE's identifier is
the one printed.

```{.cobol .body .compile .run dd="REPORT SYSOUT=Z"}
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT REPORT-FILE ASSIGN TO UT-S-REPORT.
       DATA DIVISION.
       FILE SECTION.
       FD  REPORT-FILE
           LABEL RECORDS ARE OMITTED
           REPORT IS STAFF-LIST.
       WORKING-STORAGE SECTION.
       01  CARD.
           05  DEPT            PIC XX.
           05  FILLER          PIC X.
           05  EMPLOYEE        PIC X(10).
           05  FILLER          PIC X(67).
       01  ONE                 PIC 9 VALUE 1.
       REPORT SECTION.
       RD  STAFF-LIST
           CONTROL IS DEPT
           PAGE LIMIT IS 9 LINES
           HEADING 1
           FIRST DETAIL 3
           LAST DETAIL 6
           FOOTING 6.
       01  TYPE PH LINE 1.
           05  COLUMN 1        PIC X(5)  VALUE 'STAFF'.
       01  STAFF-LINE TYPE DE LINE PLUS 1.
           05  COLUMN 1        PIC XX    SOURCE DEPT GROUP INDICATE.
           05  COLUMN 5        PIC X(10) SOURCE EMPLOYEE.
       01  DEPT-COUNT TYPE CF DEPT LINE PLUS 1.
           05  IN-DEPT COLUMN 5 PIC Z9   SUM ONE.
           05  COLUMN 8        PIC X(6)  VALUE 'PEOPLE'.
       01  TYPE PF LINE 8.
           05  COLUMN 1        PIC X(5)  VALUE 'PAGE'.
           05  COLUMN 6        PIC Z9    SOURCE PAGE-COUNTER.
       PROCEDURE DIVISION.
       DECLARATIVES.
       COUNT-CHECK SECTION.
           USE BEFORE REPORTING DEPT-COUNT.
       COUNT-PARA.
           IF IN-DEPT = 1
               SUPPRESS PRINTING.
       END DECLARATIVES.
       MAIN-LINE SECTION.
       START-UP.
           OPEN OUTPUT REPORT-FILE.
           INITIATE STAFF-LIST.
       NEXT-CARD.
           MOVE HIGH-VALUES TO CARD.
           ACCEPT CARD.
           IF CARD NOT = HIGH-VALUES
               GENERATE STAFF-LINE
               GO TO NEXT-CARD.
           TERMINATE STAFF-LIST.
           CLOSE REPORT-FILE.
           STOP RUN.
```

```{.input}
A1 ADAMS
A1 BAKER
B2 CLARK
C3 DAVIS
C3 EVANS
C3 FISHER
```

```{.output}
STAFF

A1  ADAMS
    BAKER
     2 PEOPLE
B2  CLARK

PAGE  1
STAFF

C3  DAVIS
    EVANS
    FISHER
     3 PEOPLE

PAGE  2
```

The capture leaves out the skip to a new page, so the two pages run on
here.  B2's footing is suppressed, and DAVIS doesn't fit on lines 3 to
6 of the first page, so the page footing goes on line 8 and DAVIS starts
the second page, with its department shown again.

