# Tables

A table is an item described with OCCURS: a row of like items, one
name for them all, told apart by an occurrence number.  This chapter
covers the OCCURS clause, how an occurrence is referred to, and SET
and SEARCH, the statements made for tables.

## The OCCURS clause

```
OCCURS integer-1 TIMES
    [{ASCENDING | DESCENDING} KEY IS data-name-1 ...] ...
    [INDEXED BY index-name-1 ...]
OCCURS integer-1 TO integer-2 TIMES DEPENDING ON data-name-2
    [{ASCENDING | DESCENDING} KEY IS data-name-1 ...] ...
    [INDEXED BY index-name-1 ...]
```

OCCURS goes on an item below level 01, never on 01, 77 or 88.  The item
and everything under it are repeated integer-1 times, one after the
other with no gaps.  An item under an OCCURS may itself have OCCURS, to
three levels: a table of up to three dimensions.

```
       01  SALES-TABLE.
           05  REGION OCCURS 4 TIMES INDEXED BY RX.
               10  REGION-NAME    PIC X(10).
               10  MONTH-SALES    PIC S9(7) COMP-3
                                  OCCURS 12 TIMES INDEXED BY MX.
```

REGION is 4 occurrences of 17 bytes: the name and twelve four-byte
packed items.  MONTH-SALES has two dimensions, region and month.

- **KEY** names items inside the table, in order of importance, by
  which the table is in ASCENDING or DESCENDING order.  The program
  keeps them in that order; COBC370 does not check it.  SEARCH ALL
  depends on it.
- **INDEXED BY** declares index-names for the table (below).  They are
  not described anywhere else.
- **DEPENDING ON** makes a variable table.  Storage is laid out for
  integer-2 occurrences.  The integer item data-name-2 says how many
  occurrences there are, from integer-1 to integer-2, and so how long
  every group that holds the table is: a statement that names the
  group neither reads nor changes what is past that.  The table must be the last
  thing in its record, and a record may hold only one.  It may be in
  WORKING-STORAGE or the LINKAGE SECTION.  In a file's record it would
  mean variable-length records, which COBC370 does not implement.

An OCCURS may pass 32,768, where IKFCBL00 stops (section 1.2).

VALUE is not allowed on an item with OCCURS or under one.  A table with
fixed contents is written as a list of VALUEs, with the table
REDEFINING it (section 4.7):

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  MONTH-VALUES.
           05  FILLER      PIC X(9) VALUE 'JAN31FEB2'.
           05  FILLER      PIC X(9) VALUE '8MAR31APR'.
           05  FILLER      PIC X(9) VALUE '30MAY31JU'.
           05  FILLER      PIC X(9) VALUE 'N30JUL31A'.
           05  FILLER      PIC X(9) VALUE 'UG31SEP30'.
           05  FILLER      PIC X(9) VALUE 'OCT31NOV3'.
           05  FILLER      PIC X(6) VALUE '0DEC31'.
       01  MONTH-TABLE REDEFINES MONTH-VALUES.
           05  MONTH-ENTRY OCCURS 12 TIMES.
               10  MONTH-NAME  PIC X(3).
               10  MONTH-DAYS  PIC 99.
       01  M               PIC 99.
       PROCEDURE DIVISION.
           PERFORM SHOW-MONTH VARYING M FROM 1 BY 5 UNTIL M > 12.
           STOP RUN.
       SHOW-MONTH.
           DISPLAY MONTH-NAME (M) ' ' MONTH-DAYS (M).
```

```{.output}
JAN 31
JUN 30
NOV 30
```

## Subscripts and indexes

```
data-name ({subscript | index-name [{+ | -} integer]} ...)
```

An item in a table is referred to by its name and an occurrence number
for each OCCURS above it, outermost first, in parentheses.  The numbers
are separated by spaces or commas.  Each is one of these:

- an integer literal, 1 or more;
- an integer data item, of any usage: a **subscript**;
- an **index-name**, with `+` or `-` and an integer if wanted:
  `MONTH-SALES (RX, MX + 1)`.  This is relative indexing, and the sign
  needs a space on each side.  An integer data item may not have `+` or
  `-`; that is COBOL-85.

An item in a table must have all its subscripts.  Without them, or
with the wrong number, it is an error, as IKFCBL00 makes it
(IKF4076I):

```{.cobol .body .refuse expect="CELL needs 2 subscripts"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  GRID.
           05  GRID-ROW OCCURS 3 TIMES.
               10  CELL    PIC 9 OCCURS 3 TIMES.
       PROCEDURE DIVISION.
           MOVE 0 TO CELL.
           STOP RUN.
```

Subscripts are not checked against the table's size at run time.  An
occurrence number of 0, or past the end, refers to whatever storage
lies there.

## Index-names and SET

An index-name holds an occurrence number of its table.  It is a
fullword that no other item describes.  It is changed only by SET,
SEARCH and PERFORM VARYING, and it may be compared with an integer, an
item or another index-name in a relation condition.

```
SET {index-name | identifier} ... TO {index-name | identifier | integer}
SET index-name ... {UP BY | DOWN BY} {identifier | integer}
```

**SET TO** puts an occurrence number into each receiving index-name,
or copies an index-name's occurrence number into an integer item.  A
literal must be a positive integer.  **UP BY** and **DOWN BY** add to
and subtract from index-names only; an integer item is changed with ADD
and SUBTRACT.

An **index data item**, `USAGE IS INDEX`, is a fullword that holds an
occurrence number for later, without belonging to any table.  SET
moves to and from it.  An index-name or index data item may not be
DISPLAYed; SET an integer item from it, and DISPLAY that.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  GRID.
           05  GRID-ROW OCCURS 3 TIMES INDEXED BY RX.
               10  CELL    PIC 9 OCCURS 4 TIMES INDEXED BY CX.
       01  SAVED           USAGE IS INDEX.
       01  ROW-NO          PIC 9.
       PROCEDURE DIVISION.
           MOVE ALL '0' TO GRID.
           PERFORM FILL-ROW VARYING RX FROM 1 BY 1 UNTIL RX > 3.
           DISPLAY GRID.
           SET RX TO 2.
           SET CX TO 1.
           DISPLAY CELL (RX, CX) CELL (RX, CX + 1) CELL (RX + 1, CX).
           SET SAVED TO RX.
           SET RX UP BY 1.
           SET ROW-NO TO RX.
           DISPLAY 'ROW ' ROW-NO.
           SET RX TO SAVED.
           IF RX = 2 DISPLAY 'BACK TO 2'.
           STOP RUN.
       FILL-ROW.
           PERFORM FILL-CELL VARYING CX FROM 1 BY 1 UNTIL CX > 4.
       FILL-CELL.
           SET ROW-NO TO RX.
           MOVE ROW-NO TO CELL (RX, CX).
           IF CX > RX ADD 4 TO CELL (RX, CX).
```

```{.output}
155522663337
223
ROW 3
BACK TO 2
```

## SEARCH

```
SEARCH identifier-1 [VARYING {index-name-1 | identifier-2}]
    [AT END statement ...]
    {WHEN condition {statement ... | NEXT SENTENCE}} ...
```

SEARCH goes through a table one occurrence at a time, looking for one
that meets a condition.  Identifier-1 is the table: the item with
OCCURS and INDEXED BY, written without subscripts.  SEARCH uses the
table's first index-name.

1. SEARCH starts at the occurrence that index-name already holds, so
   it is SET first, usually to 1.  If the occurrence is past the end
   of the table, the search is over and the AT END statements run.
2. At each occurrence, the WHEN conditions are tested in the order
   written.  The first one that is true has its statements run, and
   then control goes on after the SEARCH, with the index-name left at
   that occurrence.
3. If none is true, the index-name steps by 1, and so does the
   VARYING item, if there is one, and SEARCH goes back to 1.

Without AT END, a search that finds nothing goes on after the SEARCH.
For a table of more than one dimension, SEARCH goes through the
innermost table named, and the program sets the indexes of the outer
dimensions.  For a DEPENDING ON table, the end is the number of
occurrences that the count item gives.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  STOCK-TABLE.
           05  STOCK-COUNT     PIC 99 VALUE 4.
           05  STOCK OCCURS 1 TO 10 TIMES DEPENDING ON STOCK-COUNT
                     INDEXED BY SX.
               10  PART-NO     PIC X(4).
               10  ON-HAND     PIC 999.
       01  WANTED              PIC X(4).
       01  POSITION-NO         PIC 99.
       PROCEDURE DIVISION.
           MOVE 'A100010' TO STOCK (1).
           MOVE 'B200000' TO STOCK (2).
           MOVE 'C300250' TO STOCK (3).
           MOVE 'D400005' TO STOCK (4).
           MOVE 'C300' TO WANTED.
           PERFORM LOOK-UP.
           MOVE 'E500' TO WANTED.
           PERFORM LOOK-UP.
           STOP RUN.
       LOOK-UP.
           SET SX TO 1.
           MOVE 1 TO POSITION-NO.
           SEARCH STOCK VARYING POSITION-NO
               AT END DISPLAY WANTED ' NOT STOCKED'
               WHEN PART-NO (SX) = WANTED AND ON-HAND (SX) = 0
                   DISPLAY WANTED ' OUT OF STOCK'
               WHEN PART-NO (SX) = WANTED
                   DISPLAY WANTED ' AT ' POSITION-NO ': ' ON-HAND (SX).
```

```{.output}
C300 AT 03: 250
E500 NOT STOCKED
```

## SEARCH ALL

```
SEARCH ALL identifier-1 [AT END statement ...]
    WHEN data-name-1 (index-name) = {identifier | literal | expression}
        [AND data-name-2 (index-name) = ...] ...
        {statement ... | NEXT SENTENCE}
```

SEARCH ALL looks a table up by its KEY items with a binary search, so
the table must have a KEY clause and must be in that order.  The WHEN
tests KEY items for equality, joined by AND.  It may test fewer keys
than the table has, but a key tested brings with it every key declared
before it.  The tests may be written in any order.  Where the
occurrence is found, the WHEN statements run with the index-name set to
it; where it is not, the AT END statements run.  The index-name's value
at the start does not matter.

The 1974 standard also lets a WHEN name a condition-name on a key.
COBC370 does not implement that.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  RATE-VALUES     PIC X(30)
                    VALUE 'A01075A02080B01100B05120C01150'.
       01  RATE-TABLE REDEFINES RATE-VALUES.
           05  RATE OCCURS 5 TIMES
                    ASCENDING KEY IS RATE-CLASS RATE-GRADE
                    INDEXED BY RTX.
               10  RATE-CLASS  PIC X.
               10  RATE-GRADE  PIC 99.
               10  RATE-PCT    PIC 999.
       PROCEDURE DIVISION.
           SEARCH ALL RATE
               AT END DISPLAY 'NO RATE'
               WHEN RATE-GRADE (RTX) = 5 AND RATE-CLASS (RTX) = 'B'
                   DISPLAY 'B05 ' RATE-PCT (RTX).
           SEARCH ALL RATE
               AT END DISPLAY 'NO RATE FOR C02'
               WHEN RATE-CLASS (RTX) = 'C' AND RATE-GRADE (RTX) = 2
                   DISPLAY 'C02 ' RATE-PCT (RTX).
           STOP RUN.
```

```{.output}
B05 120
NO RATE FOR C02
```
