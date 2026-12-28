# Handling characters

This chapter covers the statements that look inside an item's characters:
the 1974 standard's INSPECT, STRING and UNSTRING, and IBM's EXAMINE and
TRANSFORM, which came before them.  It also covers ACCEPT and DISPLAY in
full.  IKFCBL00 is a 1968 compiler and has neither INSPECT, STRING nor
UNSTRING; it does have EXAMINE and TRANSFORM, and a program that has to
compile under both compilers uses those two.

## INSPECT

```
INSPECT identifier-1 TALLYING
    {identifier-2 FOR {{ALL | LEADING} operand-1 | CHARACTERS}
        [{BEFORE | AFTER} INITIAL operand-2]} ...
INSPECT identifier-1 REPLACING
    {{ALL | LEADING | FIRST} operand-1 BY operand-3
    | CHARACTERS BY operand-3}
        [{BEFORE | AFTER} INITIAL operand-2] ...
INSPECT identifier-1 TALLYING ... REPLACING ...
```

An operand is a nonnumeric literal, a figurative constant or an
alphanumeric data item.  INSPECT scans identifier-1 from the left.  At
each character position it tries each phrase in the order written, and
the first one that matches there counts or replaces, and the scan moves
past what it matched.  A position that no phrase matches is passed over
one character at a time.  A signed numeric item is taken as its digits
alone: the sign is neither matched nor replaced.

- **ALL** matches every occurrence.  **LEADING** matches occurrences
  only while they run unbroken from where the phrase's scan begins.
  **FIRST** replaces only the first occurrence.  **CHARACTERS** matches
  any one character.
- **BEFORE INITIAL** operand-2 stops the phrase at the first occurrence
  of operand-2.  **AFTER INITIAL** starts the phrase just after it.  If
  operand-2 is not in the item, a BEFORE phrase covers the whole item
  and an AFTER phrase covers none of it.
- **TALLYING** adds to its count; it does not set it to zero first.
- A replacing operand is the same length as the one it replaces, and
  CHARACTERS BY takes a single character.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TEXT-LINE       PIC X(20) VALUE 'AB,CD,,EF GH'.
       01  AMOUNT          PIC X(6) VALUE '000120'.
       01  COMMAS          PIC 99 VALUE 0.
       01  BEFORE-SPACE    PIC 99 VALUE 0.
       01  ZEROS-LEFT      PIC 99 VALUE 0.
       PROCEDURE DIVISION.
           INSPECT TEXT-LINE TALLYING COMMAS FOR ALL ','
               BEFORE-SPACE FOR CHARACTERS BEFORE INITIAL ' '.
           INSPECT AMOUNT TALLYING ZEROS-LEFT FOR LEADING '0'
               REPLACING LEADING '0' BY ' '.
           DISPLAY COMMAS ' ' BEFORE-SPACE ' ' ZEROS-LEFT
               ' [' AMOUNT ']'.
           INSPECT TEXT-LINE REPLACING ALL ',' BY '/'
               AFTER INITIAL 'C'.
           DISPLAY '[' TEXT-LINE ']'.
           INSPECT TEXT-LINE REPLACING CHARACTERS BY '*'
               AFTER INITIAL ' '.
           DISPLAY '[' TEXT-LINE ']'.
           STOP RUN.
```

```{.output}
03 06 03 [   120]
[AB,CD//EF GH        ]
[AB,CD//EF **********]
```

BEFORE-SPACE is 6, not 9: the three commas before the space were
matched by the first phrase, ALL ',', and a character one phrase has
matched is not looked at by the next.

Two COBOL-85 forms are refused by name: INSPECT ... CONVERTING (use
TRANSFORM, below), and BEFORE and AFTER both in one phrase.

## STRING

```
STRING {operand-1 ... DELIMITED BY {operand-2 | SIZE}} ...
    INTO identifier-1 [WITH POINTER identifier-2]
    [ON OVERFLOW statement ...]
```

STRING joins the sending operands into identifier-1, from the left.
Each one is sent up to, but not including, the first occurrence of its
delimiter; with DELIMITED BY SIZE, it is sent whole.

- A sending item is USAGE DISPLAY: alphanumeric, a group, or a
  numeric integer, whose characters are sent as they stand.
- The receiving item is not cleared first.  The characters that STRING
  does not reach keep what they held.
- **POINTER** gives the position in identifier-1 where the first
  character goes, and STRING leaves it one past the last character
  sent.  Without POINTER, STRING starts at position 1.
- **OVERFLOW** happens when the receiving item is full and there is
  more to send, or when the pointer starts below 1 or past the end.
  STRING then stops, and the ON OVERFLOW statements run.  Without ON
  OVERFLOW, control goes on to the next statement.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  GIVEN-NAME      PIC X(10) VALUE 'JOHN'.
       01  FAMILY-NAME     PIC X(10) VALUE 'SMITH'.
       01  LINE-OUT        PIC X(20).
       01  SHORT-OUT       PIC X(5).
       01  PTR             PIC 99.
       PROCEDURE DIVISION.
           MOVE ALL '-' TO LINE-OUT.
           MOVE 1 TO PTR.
           STRING FAMILY-NAME DELIMITED BY ' '
                  ', ' DELIMITED BY SIZE
                  GIVEN-NAME DELIMITED BY ' '
               INTO LINE-OUT WITH POINTER PTR.
           DISPLAY '[' LINE-OUT '] ' PTR.
           MOVE SPACES TO SHORT-OUT.
           STRING 'ABCDEFGHIJ' DELIMITED BY SIZE INTO SHORT-OUT
               ON OVERFLOW DISPLAY 'OVERFLOW'.
           DISPLAY '[' SHORT-OUT ']'.
           STOP RUN.
```

```{.output}
[SMITH, JOHN---------] 12
OVERFLOW
[ABCDE]
```

## UNSTRING

```
UNSTRING identifier-1
    [DELIMITED BY [ALL] operand-1 [OR [ALL] operand-2] ...]
    INTO {identifier-2 [DELIMITER IN identifier-3]
                       [COUNT IN identifier-4]} ...
    [WITH POINTER identifier-5] [TALLYING IN identifier-6]
    [ON OVERFLOW statement ...]
```

UNSTRING splits identifier-1 into the receiving items, from the left.
Each receiving item gets the characters up to the next delimiter, as
an alphanumeric MOVE gives them, so a field shorter than the item is
padded with spaces at the right, or at the left if the item is
JUSTIFIED.  A numeric receiving item must be USAGE DISPLAY with no `P`
in its PICTURE; the characters are taken as an integer.  With no
DELIMITED BY, each receiving item takes as many characters as it is
long, not counting a separate sign.

- **ALL** treats a run of the delimiter as one delimiter.  Without
  ALL, two delimiters together enclose an empty field, and that field's
  receiving item is filled with spaces or zeros.
- **DELIMITER IN** receives the delimiter that ended the field.  It is
  filled with spaces when the field was ended by the end of identifier-1.
- **COUNT IN** receives the number of characters in the field, not
  counting the delimiter.
- **POINTER** gives the position in identifier-1 where the scan
  starts, and UNSTRING leaves it one past the last character examined.
- **TALLYING IN** has the number of receiving items that UNSTRING
  filled added to it.
- **OVERFLOW** happens when every receiving item has been filled and
  characters remain in identifier-1, or when the pointer is out of
  range.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  IN-REC          PIC X(24) VALUE 'ADAMS,JOHN,,BOSTON'.
       01  F1              PIC X(8).
       01  F2              PIC X(8).
       01  F3              PIC X(8).
       01  F4              PIC X(8).
       01  D1              PIC X.
       01  C1              PIC 9.
       01  C2              PIC 9.
       01  C3              PIC 9.
       01  C4              PIC 9.
       01  FIELDS          PIC 9 VALUE 0.
       PROCEDURE DIVISION.
           UNSTRING IN-REC DELIMITED BY ',' OR ALL ' '
               INTO F1 DELIMITER IN D1 COUNT IN C1
                    F2 COUNT IN C2
                    F3 COUNT IN C3
                    F4 COUNT IN C4
               TALLYING IN FIELDS
               ON OVERFLOW DISPLAY 'OVERFLOW'.
           DISPLAY '[' F1 '][' F2 '][' F3 '][' F4 ']'.
           DISPLAY D1 ' ' C1 C2 C3 C4 ' ' FIELDS.
           STOP RUN.
```

```{.output}
[ADAMS   ][JOHN    ][        ][BOSTON  ]
, 5406 4
```

## EXAMINE and TRANSFORM

```
EXAMINE identifier TALLYING {ALL | LEADING | UNTIL FIRST} literal-1
    [REPLACING BY literal-2]
EXAMINE identifier REPLACING {ALL | LEADING | FIRST | UNTIL FIRST}
    literal-1 BY literal-2
TRANSFORM identifier-1 CHARACTERS FROM operand-1 TO operand-2
```

EXAMINE is IBM's, from before INSPECT.  It works on a USAGE DISPLAY
item, and its literals are single characters.

- **TALLYING** puts its count in the special register **TALLY**, a
  five-digit binary item that EXAMINE sets rather than adds to.
  `ALL` counts every occurrence of literal-1, `LEADING` the ones before
  the first other character, and `UNTIL FIRST` the characters before
  the first occurrence of literal-1.
- **REPLACING** replaces the characters that the same words select.
  `FIRST` selects only the first occurrence.  Written after TALLYING,
  REPLACING BY replaces the characters that were counted.

TRANSFORM changes each character of identifier-1 that is in operand-1
to the character at the same place in operand-2.  If operand-2 is a
single character, every character in operand-1 changes to it.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  AMOUNT          PIC X(8) VALUE '00012,50'.
       01  CODE-WORD       PIC X(7) VALUE 'CABBAGE'.
       PROCEDURE DIVISION.
           EXAMINE AMOUNT TALLYING LEADING '0' REPLACING BY ' '.
           DISPLAY TALLY ' [' AMOUNT ']'.
           EXAMINE AMOUNT REPLACING ALL ',' BY '.'.
           EXAMINE AMOUNT TALLYING UNTIL FIRST '.'.
           DISPLAY TALLY ' [' AMOUNT ']'.
           TRANSFORM CODE-WORD CHARACTERS FROM 'ABC' TO 'XYZ'.
           DISPLAY CODE-WORD.
           STOP RUN.
```

```{.output}
00003 [   12,50]
00005 [   12.50]
ZXYYXGE
```

## DISPLAY

```
DISPLAY {identifier | literal} ... [UPON mnemonic-name]
```

DISPLAY writes its operands one after another, with nothing between
them, as one line.  The line goes to the SYSOUT DD, or to the
operator's console with UPON a mnemonic-name for CONSOLE (section 3.3).
IKFCBL00 also takes `UPON CONSOLE` and `UPON SYSOUT` with no
SPECIAL-NAMES entry, and so does COBC370.

- A **USAGE DISPLAY** item is shown as its characters, as it is stored.
  A signed item's sign is therefore in its last digit, as an overpunch
  (section 4.4), and there is no decimal point.
- A **COMPUTATIONAL or COMPUTATIONAL-3** item is shown as the digits of
  its PICTURE, converted to DISPLAY, with the sign overpunched in the
  last digit the same way.
- A **COMPUTATIONAL-1 or COMPUTATIONAL-2** item is shown in floating
  form (section 4.4).
- A **figurative constant** is shown as one character; QUOTE is the
  apostrophe, as it is everywhere in COBC370.  `ALL literal` shows the
  literal once.  HIGH-VALUE and LOW-VALUE are not implemented here.
- A **numeric literal** is shown as it is written, less a leading `+`.
- A line longer than 120 characters is continued on the next line, as
  are lines longer than the console takes with UPON CONSOLE.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  S-DISPLAY       PIC S999 VALUE -12.
       01  U-BINARY        PIC 9(4) COMP VALUE 1234.
       01  S-PACKED        PIC S9(3)V99 COMP-3 VALUE -1.5.
       01  EDITED          PIC ZZ9.99-.
       PROCEDURE DIVISION.
           MOVE S-PACKED TO EDITED.
           DISPLAY S-DISPLAY ' ' U-BINARY ' ' S-PACKED ' ' EDITED.
           DISPLAY '[' SPACE '][' ZERO '][' QUOTE '] ' 123 ' ' -1.5.
           STOP RUN.
```

```{.output}
01K 1234 0015}   1.50-
[ ][0]['] 123 -1.5
```

## ACCEPT

```
ACCEPT identifier [FROM mnemonic-name]
ACCEPT identifier FROM {DATE | DAY | TIME}
```

**ACCEPT** reads the next 80-column card from the SYSIN DD and moves it
to the identifier as an alphanumeric item, so it is cut or padded with
spaces at the right.  After the last card, ACCEPT leaves the
identifier as it was, as IKFCBL00 does (section 2.6).  So a program
that reads to the end of SYSIN moves a value the cards cannot hold to
the item before each ACCEPT, and tests for it after:

```
           MOVE HIGH-VALUES TO CARD.
           ACCEPT CARD.
           IF CARD = HIGH-VALUES GO TO NO-MORE-CARDS.
```

**FROM a mnemonic-name for CONSOLE** issues the message `COBC370:
ACCEPT FROM CONSOLE` to the operator and waits for the reply, which it
moves to the identifier.  A program usually says what it wants first,
with DISPLAY UPON CONSOLE.  IKFCBL00
also takes `FROM CONSOLE` and `FROM SYSIN` with no SPECIAL-NAMES entry,
and so does COBC370.

**FROM DATE, DAY or TIME** are the 1974 standard's, and IKFCBL00 does
not have them.  Each is moved to the identifier under the MOVE rules
as an unsigned integer:

| Form | Value | Digits |
|---|---|---|
| `DATE` | YYMMDD | 6 |
| `DAY` | YYDDD, the day of the year | 5 |
| `TIME` | HHMMSShh, to hundredths of a second | 8 |

IBM's special registers give the same facts in IKFCBL00's way.
**CURRENT-DATE** is eight characters, `MM/DD/YY`, and **TIME-OF-DAY** is
six digits, `HHMMSS`.  Both may be used wherever an item of that size
may be sent, but neither may receive.  IKFCBL00 does not let a special
register of its own be an operand of DISPLAY, ACCEPT or EXHIBIT
(IKF3028I); COBC370 does, but a program meant for both moves the
register to an item first.  TALLY is the exception, allowed by both.

```{.cobol .body .compile}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TODAY           PIC 9(6).
       01  DAY-OF-YEAR     PIC 9(5).
       01  NOW             PIC 9(8).
       01  REPLY           PIC X(10).
       01  RUN-DATE        PIC X(8).
       01  RUN-TIME        PIC 9(6).
       PROCEDURE DIVISION.
           ACCEPT TODAY FROM DATE.
           ACCEPT DAY-OF-YEAR FROM DAY.
           ACCEPT NOW FROM TIME.
           MOVE CURRENT-DATE TO RUN-DATE.
           MOVE TIME-OF-DAY TO RUN-TIME.
           DISPLAY 'RUN ON ' RUN-DATE ' AT ' RUN-TIME.
           DISPLAY 'CONTINUE? (YES/NO)' UPON CONSOLE.
           ACCEPT REPLY FROM CONSOLE.
           STOP RUN.
```
