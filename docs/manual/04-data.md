# The Data Division

## Its sections

```
DATA DIVISION.
[FILE SECTION.
 {FD or SD entry, then its record descriptions} ...]
[WORKING-STORAGE SECTION.
 {77 entry | record description} ...]
[LINKAGE SECTION.
 {77 entry | record description} ...]
[REPORT SECTION.
 {RD entry, then its report groups} ...]
```

The sections come in this order, each at most once.  WORKING-STORAGE
after LINKAGE is an error, as it is in IKFCBL00 (IKF1041I-E).  The
Communication Section is refused: the Communication module is at its
null level.

| Section | Its storage |
|---|---|
| FILE | the record areas of the files, one per file however many records describe it (chapter 8) |
| WORKING-STORAGE | the program's own, set from VALUE clauses when the program is loaded |
| LINKAGE | none: the caller's, reached through `PROCEDURE DIVISION USING` (chapter 12) |
| REPORT | the reports' lines, built when they are printed (chapter 11) |

## Data description entries

```
level-number {data-name | FILLER}
    [REDEFINES data-name]
    [PICTURE IS character-string]
    [USAGE IS {DISPLAY | COMPUTATIONAL | COMP
               | COMPUTATIONAL-1 | COMP-1 | COMPUTATIONAL-2 | COMP-2
               | COMPUTATIONAL-3 | COMP-3 | INDEX}]
    [SIGN IS {LEADING | TRAILING} [SEPARATE CHARACTER]]
    [OCCURS ...]
    [SYNCHRONIZED [LEFT | RIGHT]]
    [JUSTIFIED RIGHT]
    [BLANK WHEN ZERO]
    [VALUE IS literal].
```

The clauses may come in any order after the name.  `PIC`, `SYNC`,
`JUST` and `COMP` may be written for the long forms.  OCCURS is
described with tables in chapter 7.

**Level numbers.**  01 begins a record, and 02 to 49 are its parts, a
higher number under a lower one; they need not go up by one.  77 is an
item standing by itself, in WORKING-STORAGE or LINKAGE.  66 renames
(section 4.8), and 88 names a condition (section 4.9).  A group is an
entry with entries under it; it has no PICTURE, and its size is the
size of what is under it.  Every other entry is elementary, and needs a
PICTURE, unless it is COMP-1, COMP-2 or INDEX:

```{.cobol .body .refuse expect="X has no PICTURE and nothing under it"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  RECORD-AREA.
           05  X.
           05  Y           PIC X(10).
       PROCEDURE DIVISION.
           STOP RUN.
```

IKFCBL00 assumes `PIC 9` there, with a caution (IKF2151I-C).  That
hides the mistake rather than mending it, so it is an error here.

**Names.**  A data-name is up to 30 letters, digits and hyphens, with
at least one letter, and not beginning or ending with a hyphen.  Two
items may have the same name if they are in different groups; a
reference to one of them is then qualified, `AMOUNT OF CREDIT-LINE`,
with as many `OF` or `IN` phrases as it takes.  `FILLER` names an item
that is never referred to.  A name may not be a reserved word (appendix B).

## The PICTURE clause

The PICTURE says what kind of item it is, and its size.  A symbol may
be repeated by writing a count after it, so `9(5)` is `99999`.

| Symbol | Means |
|---|---|
| `9` | a digit |
| `A` | a letter or a space |
| `X` | any character |
| `S` | the item has a sign (it takes no character position unless SIGN IS SEPARATE) |
| `V` | where the decimal point is assumed to be (no character position) |
| `P` | a digit position assumed to be zero, beyond the stored digits (no character position) |
| `Z` `*` | a leading zero shown as a space, or as an asterisk |
| `B` `0` `/` | a space, a zero or a slash put in (`/` is new in 1974; IKFCBL00 refuses it, IKF2117I-E) |
| `,` `.` | a comma, or the decimal point, put in (exchanged by DECIMAL-POINT IS COMMA) |
| `+` `-` | the sign, shown at the left or the right, or floating |
| `CR` `DB` | shown, at the right, when the value is negative |
| `$` | the currency symbol, fixed or floating (another character by CURRENCY SIGN) |

Its symbols make each item one of these:

| Category | Its PICTURE | Example |
|---|---|---|
| alphabetic | `A` only | `PIC A(20)` |
| alphanumeric | `X`, or `A` with `9` | `PIC X(30)` |
| alphanumeric edited | `X` or `A` with `B`, `0` or `/` | `PIC XXBXXBXX` |
| numeric | `9`, with `S`, `V`, `P` | `PIC S9(5)V99` |
| numeric edited | `9` or the editing symbols | `PIC $$,$$9.99CR` |

A numeric item has at most 18 digits, `P` positions included.  An
item may be longer than IKFCBL00's 32,767 bytes: working storage as a
whole may be as large as the job's region allows.

**Editing.**  A numeric item moved to a numeric edited one is shown by
its PICTURE: leading zeros suppressed, the sign and the currency symbol
put where it says, a decimal point at V:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC S9(5)V99 VALUE -1234.5.
       01  E1              PIC ZZ,ZZ9.99.
       01  E2              PIC ***,**9.99.
       01  E3              PIC $$$,$$9.99CR.
       01  E4              PIC -----9.99.
       01  E5              PIC +ZZ,ZZ9.
       01  E6              PIC 99/99/99.
       01  E7              PIC ZZZZ9.99 BLANK WHEN ZERO.
       PROCEDURE DIVISION.
           MOVE N TO E1 E2 E3 E4 E5.
           MOVE 123199 TO E6.
           DISPLAY '[' E1 '] [' E2 '] [' E3 ']'.
           DISPLAY '[' E4 '] [' E5 '] [' E6 ']'.
           MOVE ZERO TO E7.
           DISPLAY '[' E7 ']'.
           STOP RUN.
```

```{.output}
[ 1,234.50] [**1,234.50] [ $1,234.50CR]
[ -1234.50] [- 1,234] [12/31/99]
[        ]
```

IKFCBL00 prints the same, the `/` item left out.

**Scaling.**  `P` stands for digits that are not stored.  `PIC 99PPP`
holds a number of thousands, and `PIC VPP99` the third and fourth
decimal places, the first two being taken as zero:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  THOUSANDS       PIC 99PPP.
       01  SMALL           PIC VPP99.
       01  SHOW            PIC 9(6).9(5).
       PROCEDURE DIVISION.
           MOVE 42789 TO THOUSANDS.
           MOVE THOUSANDS TO SHOW.
           DISPLAY SHOW.
           MOVE .0012345 TO SMALL.
           MOVE SMALL TO SHOW.
           DISPLAY SHOW.
           STOP RUN.
```

```{.output}
042000.00000
000000.00120
```

## The USAGE clause

| Usage | PICTURE | Storage | Bytes |
|---|---|---|---|
| DISPLAY | any | one character a position; the sign in the zone of the last digit unless the SIGN clause says otherwise | one a position |
| COMP | `S9(1)` to `S9(4)` | binary halfword | 2 |
| COMP | `S9(5)` to `S9(9)` | binary fullword | 4 |
| COMP-3 | numeric | packed decimal, two digits a byte, the sign in the last half-byte | digits / 2 + 1 |
| COMP-1 | none | short hexadecimal floating point, about 7 digits | 4 |
| COMP-2 | none | long hexadecimal floating point, about 17 digits | 8 |
| INDEX | none | an occurrence number, for SET (chapter 7) | 4 |

USAGE on a group applies to every elementary item under it that does
not say otherwise.  A binary item is not cut to its PICTURE's digits
when it is stored: it holds what its halfword or fullword holds, as
IKFCBL00's do with NOTRUNC (section 1.4).  COMP over 9 digits is not
implemented (section 1.6).  `COMP-4` is OS/VS COBOL's, and is refused.

## SIGN, SYNCHRONIZED, JUSTIFIED and BLANK WHEN ZERO

**SIGN** says where a DISPLAY item's sign is: in the zone of the first
digit or of the last (LEADING or TRAILING, TRAILING when there is no
SIGN clause), or as a character of its own before or after the digits
(SEPARATE).  The PICTURE must have an `S`; a separate sign counts in
the item's size.  A sign in a zone makes the digit print as a letter or
a brace: a negative 2 is `K`, a negative 0 is `}`.  IKFCBL00, being of the 1968 standard, has no SIGN
clause (IKF1037I-E).

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  T               PIC S999 VALUE -12.
       01  L               PIC S999 SIGN LEADING VALUE -12.
       01  TS              PIC S999 SIGN TRAILING SEPARATE VALUE -12.
       01  LS              PIC S999 SIGN LEADING SEPARATE VALUE -12.
       PROCEDURE DIVISION.
           DISPLAY T ' ' L ' ' TS ' ' LS.
           STOP RUN.
```

```{.output}
01K }12 012- -012
```

**SYNCHRONIZED** puts a binary item on its boundary: a halfword on an
even address, a fullword on a multiple of four.  IKFCBL00 does that by
putting slack bytes before the item where it needs them.  COBC370 puts
in none, and lays out every record with no gaps, so a record described
here has the same layout as the same record handed to an assembler
routine.  It checks instead that a SYNCHRONIZED item already falls on
its boundary, counted from the start of its 01, which is on a
doubleword, and refuses it where it does not:

```{.cobol .body .refuse expect="H is SYNCHRONIZED but would need 1 byte of padding"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  R.
           05  CODE-BYTE   PIC X.
           05  H           PIC S9(4) COMP SYNC.
       PROCEDURE DIVISION.
           STOP RUN.
```

Write the slack as a FILLER of the size the message gives, and the
record has IKFCBL00's layout.  A SYNCHRONIZED item in a table must be on
its boundary in every occurrence, so an occurrence too short for that is
refused too, with the size of the FILLER to put at its end:

```{.cobol .body .refuse expect="3 bytes of padding at the end of each occurrence of T"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  R.
           05  T OCCURS 3 TIMES.
               10  F       PIC S9(9) COMP SYNC.
               10  A-BYTE  PIC X.
       PROCEDURE DIVISION.
           STOP RUN.
```

An item that REDEFINES another stays where the other is, with a caution
if that is not its boundary.

**JUSTIFIED RIGHT** on an alphabetic or alphanumeric item puts what is
moved into it at the right, filling or cutting at the left.

**BLANK WHEN ZERO** on a numeric or numeric edited DISPLAY item shows
it as spaces when its value is zero (E7 above).  The item is numeric
edited then, whatever its PICTURE: it may receive the result of
arithmetic but not be an operand, and is compared as characters.

## The VALUE clause

VALUE gives an item in working storage the value it has when the
program starts.  The literal is of the item's own class: numeric for a
numeric item, nonnumeric for an alphanumeric or alphabetic one, and
nonnumeric for a numeric edited one, the characters as they are to
stand.  A figurative constant may be used where it fits the class:
ZERO anywhere but an edited item, SPACES, LOW-VALUES, HIGH-VALUES,
QUOTES and `ALL literal` for an alphanumeric one.  A literal longer
than its item is cut, with a caution.

VALUE may be given to a group.  Its literal, nonnumeric or
figurative, is laid over the whole group as characters, padded at the
right with spaces, whatever the items under it are; none of them may
then have VALUE, USAGE other than DISPLAY, JUSTIFIED or SYNCHRONIZED:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TITLE-LINE      VALUE 'NAME      AMOUNT'.
           05  T-NAME      PIC X(10).
           05  T-AMOUNT    PIC X(6).
           05  T-REST      PIC X(4).
       01  RULE-LINE       VALUE ALL '*-'.
           05  R-START     PIC X(5).
           05  R-END       PIC X(3).
       PROCEDURE DIVISION.
           DISPLAY '[' TITLE-LINE ']'.
           DISPLAY '[' T-AMOUNT ']'.
           DISPLAY '[' RULE-LINE '] [' R-END ']'.
           STOP RUN.
```

```{.output}
[NAME      AMOUNT    ]
[AMOUNT]
[*-*-*-*-] [-*-]
```

IKFCBL00 prints the same, but cautions when the literal is shorter
than the group (IKF2141I-C), where the standard pads it.

VALUE is not allowed:

- on an item with OCCURS or under one; set a table in the Procedure
  Division (IKFCBL00 refuses it too, IKF2149I-E);
- in an entry with REDEFINES or under one (IKF2119I-E):

```{.cobol .body .refuse expect="VALUE is not allowed in an entry with REDEFINES"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  DATE-AREA.
           05  DATE-X      PIC X(6) VALUE '123199'.
           05  DATE-9      REDEFINES DATE-X PIC 9(6) VALUE 123199.
       PROCEDURE DIVISION.
           STOP RUN.
```

In the FILE and LINKAGE sections VALUE means nothing, except on a
condition-name: the storage is the file's or the caller's.  There it is
taken as comment with a warning, as IKFCBL00 takes it (IKF2125I-W):

```{.cobol .body .warn expect="VALUE in the FILE or LINKAGE SECTION is taken as comment"}
       DATA DIVISION.
       LINKAGE SECTION.
       01  PARM-AREA       PIC X(10) VALUE SPACES.
       PROCEDURE DIVISION USING PARM-AREA.
           STOP RUN.
```

## The REDEFINES clause

REDEFINES describes again the storage of the item it names, which must
be at the same level and come just before it, or just before another
redefinition of it:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  DATE-AREA.
           05  DATE-X      PIC X(6) VALUE '123199'.
           05  DATE-9      REDEFINES DATE-X PIC 9(6).
           05  DATE-PARTS  REDEFINES DATE-X.
               10  MM      PIC 99.
               10  DD      PIC 99.
               10  YY      PIC 99.
       PROCEDURE DIVISION.
           ADD 1 TO DATE-9.
           DISPLAY YY '/' MM '/' DD.
           STOP RUN.
```

```{.output}
00/12/32
```

An item that defines new storage may not come between:

```{.cobol .body .refuse expect="a REDEFINES must follow the item it redefines"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  R.
           05  A           PIC X(4).
           05  B           PIC X.
           05  C           REDEFINES A PIC 9(4).
       PROCEDURE DIVISION.
           STOP RUN.
```

IKFCBL00 makes that a caution (IKF2154I-C); the standard forbids it.

Below level 01, the standard wants a redefinition the same size as the
item.  A shorter one is taken without a word, as IKFCBL00 takes it.  A
longer one is a warning, as in IKFCBL00 (IKF2118I-W), and the items
after it follow the longer.  At level 01 either is allowed, and the
area is the longer.  The item named may not have OCCURS; that is a
warning (IKF2123I-W), and the whole table is redefined.  Where the
standard asks a second redefinition to name the original item, both
IKFCBL00 and COBC370 also take one that names the first redefinition.

## Level 66: RENAMES

```
66 data-name-1 RENAMES data-name-2 [{THRU | THROUGH} data-name-3].
```

A level-66 entry follows the last entry of its record and gives
another name to an item of it, or to a run of items from data-name-2
to data-name-3:

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  CUSTOMER.
           05  CUST-NO     PIC X(4) VALUE 'C042'.
           05  CUST-NAME   PIC X(8) VALUE 'SMITH'.
           05  CUST-CITY   PIC X(6) VALUE 'OMAHA'.
       66  NAME-AND-CITY RENAMES CUST-NAME THRU CUST-CITY.
       PROCEDURE DIVISION.
           DISPLAY '[' NAME-AND-CITY ']'.
           STOP RUN.
```

```{.output}
[SMITH   OMAHA ]
```

## Level 88: condition-names

```
88 condition-name {VALUE IS | VALUES ARE}
    literal-1 [{THRU | THROUGH} literal-2]
    [literal-3 [{THRU | THROUGH} literal-4]] ... .
```

A condition-name stands for a test of the item before it: that its
value is one of those listed, or within one of the ranges.  The item
may be a group, which is then compared as alphanumeric.  `SET
condition-name TO TRUE` is COBOL-85's, and there is none here; move
the value instead.

```{.cobol .body .compile .run}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  MARITAL-STATUS  PIC X.
           88  MARRIED     VALUE 'M'.
           88  UNMARRIED   VALUES 'S' 'D' 'W'.
       01  AGE             PIC 999.
           88  MINOR       VALUE 0 THRU 17.
           88  RETIRED     VALUE 65 THRU 999.
       PROCEDURE DIVISION.
           MOVE 'W' TO MARITAL-STATUS.
           MOVE 70 TO AGE.
           IF UNMARRIED DISPLAY 'UNMARRIED'.
           IF NOT MARRIED AND RETIRED DISPLAY 'RETIRED, NOT MARRIED'.
           IF MINOR DISPLAY 'MINOR'.
           STOP RUN.
```

```{.output}
UNMARRIED
RETIRED, NOT MARRIED
```
