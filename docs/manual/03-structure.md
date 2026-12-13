# The program, and its first two divisions

## The four divisions

A program is four divisions, in this order:

| Division | What it holds |
|---|---|
| IDENTIFICATION | the program's name, and comment |
| ENVIRONMENT | the computer, the devices and switches, the files |
| DATA | the files' records, working storage, the linkage section, reports |
| PROCEDURE | the statements |

The 1974 standard requires all four, and requires the Environment
Division to hold a Configuration Section with SOURCE-COMPUTER and
OBJECT-COMPUTER in it (II-5).  IKFCBL00 requires the ENVIRONMENT and
DATA DIVISION headers (IKF1128I-W and IKF1130I-E without them), but not
the Configuration Section.  COBC370 requires only the IDENTIFICATION
DIVISION, with PROGRAM-ID, and the PROCEDURE DIVISION: a division with
nothing in it may be left out.  The examples in this manual lean on
that.  A program meant for IKFCBL00 as well should have all four
headers, and is no worse for them here:

```{.cobol .compile .run}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. HELLO.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       PROCEDURE DIVISION.
           DISPLAY 'HELLO'.
           STOP RUN.
```

```{.output}
HELLO
```

`ID DIVISION` may be written for `IDENTIFICATION DIVISION`, as IBM's
compilers allow.

## The Identification Division

```
IDENTIFICATION DIVISION.
PROGRAM-ID. program-name.
[AUTHOR. [comment-entry] ...]
[INSTALLATION. [comment-entry] ...]
[DATE-WRITTEN. [comment-entry] ...]
[DATE-COMPILED. [comment-entry] ...]
[SECURITY. [comment-entry] ...]
[REMARKS. [comment-entry] ...]
```

### PROGRAM-ID

The program-name becomes the program's external name: the name of its
control section, the name the linkage editor and other programs know
it by.  An external name on MVS is at most 8 characters, letters and
digits, beginning with a letter.  A COBOL program-name is a COBOL
word, up to 30 characters with hyphens, so a name that is not already
an external name is made into one by IKFCBL00's rule, which COBC370
follows:

- the first 8 characters are used, and the rest dropped;
- each hyphen becomes the digit `0`;
- a leading digit becomes a letter: `1` to `9` become `A` to `I`, and
  `0` becomes `J`.

| Program-name | External name |
|---|---|
| `PAYROLL` | `PAYROLL` |
| `PAY-ROLL` | `PAY0ROLL` |
| `PAYROLL-PROGRAM` | `PAYROLL0` |
| `PAYROLLPROG` | `PAYROLLP` |
| `1ABC` | `AABC` |

The same rule makes the name in `CALL 'literal'` and `CANCEL 'literal'`
(chapter 12), so `CALL 'PAY-ROLL'` reaches `PROGRAM-ID. PAY-ROLL.`.
It also means two names alike in their first 8 characters are one
program to the linkage editor: `PAYROLL-A` and `PAYROLL-B` are both
`PAYROLL0`.  The program-name may be written as a nonnumeric literal,
`PROGRAM-ID. 'PAYROLL'.`, as IKFCBL00 also allows.

The names COBC370 gives its own routines inside the module begin
`COB`; a program should not be called by one of those (`COBRT`,
`COBDISP` and the like).

### The comment-entries

AUTHOR, INSTALLATION, DATE-WRITTEN, DATE-COMPILED and SECURITY are the
standard's, and REMARKS is IBM's.  Each is followed by a
comment-entry: anything at all, to the end of its line and on every
following line whose area A is blank.  The compiler does not read it,
so a quotation mark or a reserved word in it does no harm:

```{.cobol .compile}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       AUTHOR. J. O'BRIEN.
       DATE-WRITTEN. MARCH 1976.
       REMARKS. READS THE CARDS AND WRITES THE DATA DIVISION
           TOTALS.  "PROCEDURE" AND "ENVIRONMENT" ARE ONLY WORDS HERE.
       PROCEDURE DIVISION.
           STOP RUN.
```

IKFCBL00 writes the date of the compile into the DATE-COMPILED
paragraph of its listing.  COBC370 writes no listing, and leaves it
as it is.

A word in area A that is none of these is taken as more comment, with
a warning, as IKFCBL00 takes it (IKF1087I-W):

```{.cobol .warn expect="'PURPOSE' is not a paragraph of the IDENTIFICATION DIVISION"}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       PURPOSE. TO SHOW A WARNING.
       PROCEDURE DIVISION.
           STOP RUN.
```

unless the line looks like a misspelled division header, which is an
error rather than a division read as comment:

```{.cobol .refuse expect="'ENVIROMENT' is not a division"}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       ENVIROMENT DIVISION.
       PROCEDURE DIVISION.
           STOP RUN.
```

## The Environment Division

```
ENVIRONMENT DIVISION.
[CONFIGURATION SECTION.
 [SOURCE-COMPUTER. computer-name [WITH DEBUGGING MODE].]
 [OBJECT-COMPUTER. computer-name
     [MEMORY SIZE integer {WORDS | CHARACTERS | MODULES}]
     [PROGRAM COLLATING SEQUENCE IS alphabet-name]
     [SEGMENT-LIMIT IS segment-number].]
 [SPECIAL-NAMES. ...]]
[INPUT-OUTPUT SECTION.
 FILE-CONTROL. {file-control-entry} ...
 [I-O-CONTROL. ...]]
```

### SOURCE-COMPUTER and OBJECT-COMPUTER

The computer-names are not checked: `IBM-370`, `IBM-360-H50` and
anything else are taken alike.  `WITH DEBUGGING MODE` is accepted and
changes nothing, the Debug module being at its null level; debugging
lines are comments either way (section 2.3).  `MEMORY SIZE` is
accepted and changes nothing; the job's REGION is what bounds a
program.  `SEGMENT-LIMIT` is described in chapter 13.

`PROGRAM COLLATING SEQUENCE` is a 1974 clause that IKFCBL00 does not
have (IKF1004I-E).  COBC370 implements only the native collating
sequence, EBCDIC, so the clause may name only an alphabet-name that
stands for `NATIVE` or `EBCDIC`, and then it changes nothing.  Any
other is refused, not ignored, because comparisons in the program
would not come out as it asked:

```{.cobol .refuse expect="which is not the native EBCDIC one"}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370
           PROGRAM COLLATING SEQUENCE IS ASCII.
       SPECIAL-NAMES.
           ASCII IS STANDARD-1.
       PROCEDURE DIVISION.
           STOP RUN.
```

### SPECIAL-NAMES

```
SPECIAL-NAMES.
    [implementor-name IS mnemonic-name] ...
    [switch-name [IS mnemonic-name]
        [ON STATUS IS condition-name]
        [OFF STATUS IS condition-name]] ...
    [alphabet-name IS {STANDARD-1 | NATIVE | EBCDIC | literal ...}] ...
    [CURRENCY SIGN IS literal]
    [DECIMAL-POINT IS COMMA].
```

The implementor-names, and what their mnemonic-names may be used for:

| Implementor-name | Used in | Means |
|---|---|---|
| `SYSOUT`, `SYSLST` | `DISPLAY ... UPON` | the SYSOUT DD (section 2.6) |
| `SYSIN`, `SYSIPT` | `ACCEPT ... FROM` | the SYSIN DD |
| `CONSOLE` | both | the operator's console |
| `C01` to `C12` | `WRITE ... ADVANCING` | skip to that channel of the carriage tape |
| `CSP` | `WRITE ... ADVANCING` | no spacing: print over the last line |
| `UPSI-0` to `UPSI-7`, `SWITCH-0` to `SWITCH-7` | conditions | the eight switches (section 2.6) |

Any other implementor-name is accepted in SPECIAL-NAMES and refused
where its mnemonic-name is used.  `DISPLAY UPON SYSPUNCH`, which
IKFCBL00 has, is one of those.  At most 16 mnemonic-names may be
declared.

```{.cobol .compile}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SPECIAL-NAMES.
           C01 IS TOP-OF-PAGE
           CONSOLE IS OPERATOR
           UPSI-1 ON STATUS IS RERUN-REQUESTED.
       PROCEDURE DIVISION.
           IF RERUN-REQUESTED
               DISPLAY 'RERUN OF THE LAST CYCLE' UPON OPERATOR.
           STOP RUN.
```

An alphabet-name (a 1974 clause, refused by IKFCBL00) is accepted in
all four of its forms, and is used by the PROGRAM COLLATING SEQUENCE
clause above and by `CODE-SET` (chapter 8).  Only `NATIVE` and
`EBCDIC` have a meaning; the others are refused where they are used.
`COLLATING SEQUENCE` on `SORT` and `MERGE` is not implemented at all
(chapter 10).

**CURRENCY SIGN** names the character a PICTURE uses for the currency
symbol in place of `$`.  It may not be a digit, a space, a letter that
already means something in a PICTURE (`A B C D P R S V X Z`), or one of
`+ - , . * / ; ( ) " ' =`.

**DECIMAL-POINT IS COMMA** exchanges the roles of comma and period, in
PICTURE strings and in numeric literals alike:

```{.cobol .compile .run}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SPECIAL-NAMES.
           CURRENCY SIGN IS 'L'
           DECIMAL-POINT IS COMMA.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  PRICE           PIC 9(5)V99 VALUE 1234,5.
       01  PRICE-OUT       PIC LLL.LL9,99.
       PROCEDURE DIVISION.
           MOVE PRICE TO PRICE-OUT.
           DISPLAY PRICE-OUT.
           COMPUTE PRICE = PRICE * 2,5.
           MOVE PRICE TO PRICE-OUT.
           DISPLAY PRICE-OUT.
           STOP RUN.
```

```{.output}
 L1.234,50
 L3.086,25
```

With DECIMAL-POINT IS COMMA, a comma between two digits is a decimal
point, so a list of numeric literals must have a space after each
comma.  Here `1,2` is one and two tenths, and `1, 2` is two literals,
as IKFCBL00 also has them:

```{.cobol .compile .run}
       IDENTIFICATION DIVISION.
       PROGRAM-ID. EX.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SPECIAL-NAMES.
           DECIMAL-POINT IS COMMA.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  N               PIC 9(3)V9 VALUE ZERO.
       PROCEDURE DIVISION.
           ADD 1,2 TO N.
           DISPLAY N.
           ADD 1, 2 TO N.
           DISPLAY N.
           STOP RUN.
```

```{.output}
0012
0042
```

## The Input-Output Section

FILE-CONTROL holds one SELECT entry for each file, naming it, the DD
statement it is assigned to, and its organization and access.
Chapter 8 describes the entry for sequential files, chapter 9 for
relative and indexed ones, and chapter 10 for sort files.

I-O-CONTROL:

| Entry | Here |
|---|---|
| `SAME RECORD AREA FOR file ...` | the files share one record area: a record read through one is there in the others |
| `SAME AREA`, `SAME SORT AREA` | accepted; changes nothing |
| `RERUN` | accepted; changes nothing |
| `MULTIPLE FILE TAPE` | accepted; the DD statement's LABEL parameter says where a file is |
| `APPLY CYL-OVERFLOW OF n TRACKS ON file` | an ISAM file's cylinder overflow, as IKFCBL00 has it (chapter 9) |
| other `APPLY` clauses | accepted; change nothing |
