# The Procedure Division

This chapter covers the division's structure, conditions, the
statements that direct control, MOVE and arithmetic.  Chapter 6
describes the statements that work on characters (INSPECT, STRING,
UNSTRING, EXAMINE and TRANSFORM), and later chapters the statements of
each module: files, tables, sorting, reports and calls.

## Structure

```
PROCEDURE DIVISION [USING data-name ...].
[DECLARATIVES.
 {section-name SECTION [segment-number].
  USE sentence.
  {paragraph}...}...
 END DECLARATIVES.]
{section-name SECTION [segment-number].
 {paragraph}...}...
| {paragraph}...
```

A paragraph is a paragraph-name followed by a period and its
sentences; a sentence is one or more statements ended by a period.  A
paragraph-name is a word of up to 30 letters, digits and hyphens, and,
unlike a data-name, may be all digits: `0100.` is a paragraph.  The
division is either all sections or all paragraphs; a paragraph-name
need only be unique within its section, and a reference to one is
qualified with `OF section-name` where it is not.

USING names the LINKAGE SECTION items that a calling program passes,
or that MVS passes from the EXEC statement's PARM (section 2.6,
chapter 12).  The declaratives hold USE procedures for input-output
errors (chapter 8) and the Report Writer (chapter 11).  Segment-numbers
are chapter 13.

## Conditions

### Relation conditions

```
operand-1 IS [NOT] {GREATER THAN | > | LESS THAN | <
                   | EQUAL TO | =} operand-2
```

An operand is a data item, a literal, a figurative constant or an
arithmetic expression.  Two numeric operands are compared by value,
whatever their usage and scale.  Otherwise both are compared as
characters, the shorter one taken as padded with spaces at the right,
in the EBCDIC collating sequence: lower case before upper case, letters
before digits.  A numeric operand compared with characters must be an
integer, a `DISPLAY` item or a literal.  Its sign is dropped, but a
signed item compared with a group is compared as its bytes stand.  `IF CODE-X = 1` with a `PIC X(3)` holding `001` is false; `1`
there is one character.

`>=`, `<=`, `<>` and `GREATER THAN OR EQUAL TO` are COBOL-85, and
refused with what to write instead:

```{.cobol .body .refuse expect="write NOT LESS THAN"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  A               PIC 99 VALUE 5.
       PROCEDURE DIVISION.
           IF A GREATER THAN OR EQUAL TO 3 DISPLAY 'YES'.
           STOP RUN.
```

### Class, sign, condition-name and switch conditions

```
identifier IS [NOT] {NUMERIC | ALPHABETIC}
arithmetic-expression IS [NOT] {POSITIVE | NEGATIVE | ZERO}
condition-name
```

NUMERIC is true of an item whose characters are all digits, with a
valid sign where the PICTURE has an S.  ALPHABETIC is true of an
item of letters and spaces.  A condition-name is true when its item
holds one of its values (section 4.9), and a switch's condition-names
are true according to the switch (section 2.6).

### Combined and abbreviated conditions

Conditions are combined with AND, OR and NOT, with parentheses where
the default is not wanted: NOT before AND, AND before OR.  Where a
condition repeats its subject, or its subject and operator, they may be
left out:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  CODE-VALUE      PIC 99 VALUE 12.
       PROCEDURE DIVISION.
           IF CODE-VALUE = 10 OR 11 OR 12
               DISPLAY 'ONE OF 10, 11, 12'.
           IF CODE-VALUE > 5 AND < 20
               DISPLAY 'BETWEEN 5 AND 20'.
           IF CODE-VALUE NOT = 11 AND 13
               DISPLAY 'NEITHER 11 NOR 13'.
           IF NOT (CODE-VALUE < 10 OR CODE-VALUE > 15)
               DISPLAY 'FROM 10 TO 15'.
           STOP RUN.
```

```{.output}
ONE OF 10, 11, 12
BETWEEN 5 AND 20
NEITHER 11 NOR 13
FROM 10 TO 15
```

## IF

```
IF condition [THEN] {statement ... | NEXT SENTENCE}
    [{ELSE | OTHERWISE} {statement ... | NEXT SENTENCE}]
```

The statements after the condition run when it is true, those after
ELSE when it is false; then control goes on after the IF.  An IF ends
at its period, or at the ELSE of an enclosing IF: an ELSE belongs to
the nearest IF that has none.  NEXT SENTENCE goes past the next period.
`THEN` and `OTHERWISE` are IBM's, and IKFCBL00 takes them as well.
COBOL-85's END-IF is refused (section 1.7): a nested IF here ends with
its sentence, or with an ELSE.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  BALANCE         PIC S9(5) VALUE -20.
       01  LIMIT-AMOUNT    PIC S9(5) VALUE 100.
       PROCEDURE DIVISION.
           IF BALANCE NOT NEGATIVE
               DISPLAY 'IN CREDIT'
           ELSE
               IF BALANCE + LIMIT-AMOUNT POSITIVE
                   DISPLAY 'OVERDRAWN, WITHIN THE LIMIT'
               ELSE
                   NEXT SENTENCE.
           DISPLAY 'DONE'.
           STOP RUN.
```

```{.output}
OVERDRAWN, WITHIN THE LIMIT
DONE
```

## Transfers of control

### GO TO, and GO TO DEPENDING ON

```
GO TO procedure-name
GO TO procedure-name-1 procedure-name-2 ... DEPENDING ON identifier
```

With DEPENDING ON, control goes to the first procedure if the item is
1, the second if it is 2, and so on; if it is none of them, control
goes on to the next statement.

### ALTER

```
ALTER procedure-name-1 TO [PROCEED TO] procedure-name-2 ...
```

Procedure-name-1 is a paragraph holding one sentence, a GO TO; ALTER
changes where that GO TO goes.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  CHOICE          PIC 9 VALUE 2.
       PROCEDURE DIVISION.
       START-UP.
           GO TO ONE TWO THREE DEPENDING ON CHOICE.
           DISPLAY 'OUT OF RANGE'.
       ONE.
           DISPLAY 'ONE'.
       TWO.
           DISPLAY 'TWO'.
           ALTER SWITCH-POINT TO PROCEED TO SECOND-TIME.
       SWITCH-POINT.
           GO TO FIRST-TIME.
       FIRST-TIME.
           DISPLAY 'FIRST TIME'.
           GO TO SWITCH-POINT.
       SECOND-TIME.
           DISPLAY 'SECOND TIME'.
       THREE.
           STOP RUN.
```

```{.output}
TWO
SECOND TIME
```

### PERFORM

```
PERFORM procedure-name-1 [{THRU | THROUGH} procedure-name-2]
    [{identifier | integer} TIMES
    | UNTIL condition
    | VARYING identifier-1 FROM {identifier-2 | literal-1}
          BY {identifier-3 | literal-2} UNTIL condition-1
      [AFTER identifier-4 FROM ... BY ... UNTIL condition-2
      [AFTER identifier-7 FROM ... BY ... UNTIL condition-3]]]
```

PERFORM runs the paragraphs or sections from procedure-name-1 to
procedure-name-2 and comes back to the statement after it.  UNTIL tests
the condition before each time through, so a condition already true
runs the procedures not at all.  VARYING sets its item from FROM, runs
the procedures until the condition is true, adding BY each time; with
AFTER, the last-named item varies fastest, and is set back to its FROM
value each time the one before it steps.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  ROW-NO          PIC 9.
       01  COL-NO          PIC 9.
       01  N               PIC 9 VALUE 0.
       PROCEDURE DIVISION.
       MAIN-LINE.
           PERFORM SHOW-CELL VARYING ROW-NO FROM 1 BY 1
               UNTIL ROW-NO > 2
               AFTER COL-NO FROM 1 BY 1 UNTIL COL-NO > 3.
           PERFORM COUNT-UP 3 TIMES.
           PERFORM COUNT-UP UNTIL N > 4.
           DISPLAY 'N ' N.
           STOP RUN.
       SHOW-CELL.
           DISPLAY ROW-NO ',' COL-NO.
       COUNT-UP.
           ADD 1 TO N.
```

```{.output}
1,1
1,2
1,3
2,1
2,2
2,3
N 5
```

The procedures PERFORMed may themselves PERFORM others, and may GO TO
within their range.  Control returns from a PERFORM when it reaches
the end of procedure-name-2, whichever way it got there; a GO TO out
of the range does not return.  An EXIT paragraph at the end of a range
gives the range an end to GO TO:

```
       PROCESS-RECORD.
           IF RECORD-TYPE NOT = 'A' GO TO PROCESS-EXIT.
           ...
       PROCESS-EXIT.
           EXIT.
```

### Ending the program

| Statement | What it does |
|---|---|
| `STOP RUN` | ends the run unit, with RETURN-CODE as the step's condition code |
| `GOBACK` | IBM's: returns to the caller, or ends the run unit in a main program |
| `EXIT PROGRAM` | in a called program, returns to the caller; elsewhere it does nothing (chapter 12) |
| `STOP literal` | shows the literal to the operator and waits for a reply, then goes on |

`STOP literal` is a WTOR, `COBC370 STOP` and the literal, answered with
an empty reply (`R nn`), as IKFCBL00's IKF000A is.  The literal may be
nonnumeric or numeric:

```{.cobol .body .compile}
       PROCEDURE DIVISION.
           STOP 'MOUNT THE MASTER TAPE, THEN REPLY'.
           DISPLAY 'GOING ON'.
           STOP RUN.
```

A program that reaches the end of its Procedure Division without
STOP RUN or GOBACK ends there, as if with STOP RUN.

## MOVE

```
MOVE {identifier-1 | literal} TO identifier-2 ...
MOVE {CORRESPONDING | CORR} identifier-1 TO identifier-2
```

MOVE puts a copy of the sending item into each receiving item, in
turn, converted to the receiver's kind:

| Receiver | What it gets |
|---|---|
| alphanumeric, alphabetic | the characters, from the left, cut or padded with spaces at the right (at the left with JUSTIFIED) |
| numeric | the value, decimal points lined up, cut or padded with zeros at both ends; the sign if it has an S, else the absolute value |
| numeric edited | the value, edited by the PICTURE (section 4.3) |
| a group | the sender's bytes, whatever its USAGE, from the left, cut or padded with spaces at the right |

A numeric item or literal sent to an alphanumeric item must be an
integer (II-75), and is sent as its digits, without the sign: `678` in a
`PIC X(5)` is followed by two spaces.  Neither, nor ZERO, may be sent to
an alphabetic item.  An alphanumeric item
sent to a numeric one is taken as an unsigned integer of its
characters.  A group sent anywhere is its bytes too, with no conversion
or editing.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  AMOUNT          PIC S9(4)V99 VALUE -1234.56.
       01  COUNTER         PIC S9(6) VALUE -123456.
       01  WHOLE           PIC 999.
       01  CHARS           PIC X(8).
       01  NAME-IN         PIC X(3) VALUE 'ABC'.
       01  RIGHT-NAME      PIC X(6) JUSTIFIED RIGHT.
       PROCEDURE DIVISION.
           MOVE AMOUNT TO WHOLE.
           MOVE COUNTER TO CHARS.
           MOVE NAME-IN TO RIGHT-NAME.
           DISPLAY WHOLE ' [' CHARS '] [' RIGHT-NAME ']'.
           STOP RUN.
```

```{.output}
234 [123456  ] [   ABC]
```

MOVE CORRESPONDING moves each item in the first group to the item of
the same name in the second, where both are elementary or one of them
is; FILLER, OCCURS, REDEFINES and RENAMES items take no part.

## Arithmetic

The operands of arithmetic are numeric.  An alphanumeric, group or
numeric edited item is refused, as it is by IKFCBL00 (IKF4019I-E); a
result may go to a numeric edited one, after GIVING or in COMPUTE.

```{.cobol .body .refuse expect="TOTAL-OUT is not a numeric item"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TOTAL-OUT       PIC ZZ9.
       PROCEDURE DIVISION.
           ADD 1 TO TOTAL-OUT.
           STOP RUN.
```

```
ADD {identifier | literal} ... TO identifier [ROUNDED] ...
ADD {identifier | literal} ... GIVING identifier [ROUNDED] ...
ADD {CORRESPONDING | CORR} identifier-1 TO identifier-2 [ROUNDED]
SUBTRACT ... FROM identifier [ROUNDED] ... [GIVING ...]
MULTIPLY {identifier | literal} BY identifier [ROUNDED] ... [GIVING ...]
DIVIDE {identifier | literal} {INTO | BY} ... [GIVING ...]
    [REMAINDER identifier]
COMPUTE identifier [ROUNDED] ... {= | EQUAL} arithmetic-expression
```

and every one of them may end with `[ON] SIZE ERROR statement ...`.

**Expressions.**  `+`, `-`, `*`, `/` and `**` (power), with a space on
each side, and unary minus; `**` before `*` and `/`, those before `+`
and `-`, left to right otherwise, with parentheses to change it.

**Intermediate results** are packed decimal, up to 31 digits.
Addition and subtraction keep the larger number of decimal places,
multiplication the sum of them.  Division keeps the receiver's
decimal places and four more, up to twelve, so a quotient is cut, not
rounded, unless ROUNDED is written.

**ROUNDED** adds one to the last digit kept when the first digit
dropped is 5 or more, away from zero.  Without it the digits are cut.

**SIZE ERROR.**  When a result has more integer digits than its
receiver, or a divisor is zero, the receiver is left as it was and the
SIZE ERROR statements run.  Without ON SIZE ERROR, the high-order
digits are lost; and a divide by zero is a program check, 0CB, which
COBC370 reports with the line (section 2.6), where IKFCBL00 abends
S0CB.  COBOL-85's NOT ON SIZE ERROR is refused.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  A               PIC S9(3)V99 VALUE 20.
       01  B               PIC S9(3)V99 VALUE 3.
       01  Q               PIC S9(3)V99.
       01  R               PIC S9(3)V99.
       01  SHORT           PIC 99.
       01  SHOW            PIC ---9.99.
       PROCEDURE DIVISION.
           DIVIDE A BY B GIVING Q.
           MOVE Q TO SHOW. DISPLAY 'CUT     ' SHOW.
           DIVIDE A BY B GIVING Q ROUNDED.
           MOVE Q TO SHOW. DISPLAY 'ROUNDED ' SHOW.
           DIVIDE B INTO A GIVING Q REMAINDER R.
           MOVE R TO SHOW. DISPLAY 'REMAINDER' SHOW.
           COMPUTE Q ROUNDED = (A + B) * 2 / -3.
           MOVE Q TO SHOW. DISPLAY 'COMPUTE ' SHOW.
           MOVE 95 TO SHORT.
           ADD 10 TO SHORT ON SIZE ERROR DISPLAY 'SIZE ERROR'.
           DISPLAY 'SHORT   ' SHORT.
           ADD 10 TO SHORT.
           DISPLAY 'SHORT   ' SHORT.
           STOP RUN.
```

```{.output}
CUT        6.66
ROUNDED    6.67
REMAINDER   0.02
COMPUTE  -15.33
SIZE ERROR
SHORT   95
SHORT   05
```

`**` with an exponent that is not a whole number, `2 ** 0.5`, is not
implemented; IKFCBL00 computes it in floating point.  A whole exponent
may be any size.
