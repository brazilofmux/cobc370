# Appendix B: Reserved Words {-}

A **reserved word** has a meaning of its own in the language and
cannot be the name of anything a program defines: not a data-name, a
condition-name, a file-name, an index-name, a paragraph or section, an
alphabet-name or a mnemonic-name.  COBC370 refuses one used as a name,
with return code 12:

```{.cobol .body .refuse expect="HEADING, a reserved word of COBOL-74"}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  HEADING         PIC X(40).
       PROCEDURE DIVISION.
           STOP RUN.
```

IKFCBL00 refuses it too, though not in so many words: it reports
`HEADING ILLEGAL AS USED`, skips the entry, and ends with return code
8.

A reserved word may appear in a nonnumeric literal, a comment line or a
comment-entry, where the compiler does not read it as a word.  A name
may contain one, too: `HEADING-LINE` and `PAGE-NO` are good names.

## The words of COBOL-74 {-}

These 300 words are the 1974 standard's list (section 5.9 of its first
part), all of them reserved in COBC370, even those for the parts of the
language it does not implement, such as the communication module's
`CD`, `QUEUE` and `SEND`:

```{=latex}
\needspace{15\baselineskip}
```

```
ACCEPT            AREAS             CF                COMP
ACCESS            ASCENDING         CH                COMPUTATIONAL
ADD               ASSIGN            CHARACTER         COMPUTE
ADVANCING         AT                CHARACTERS        CONFIGURATION
AFTER             AUTHOR            CLOCK-UNITS       CONTAINS
ALL               BEFORE            CLOSE             CONTROL
ALPHABETIC        BLANK             COBOL             CONTROLS
ALSO              BLOCK             CODE              COPY
ALTER             BOTTOM            CODE-SET          CORR
ALTERNATE         BY                COLLATING         CORRESPONDING
AND               CALL              COLUMN            COUNT
ARE               CANCEL            COMMA             CURRENCY
AREA              CD                COMMUNICATION
```

```{=latex}
\needspace{16\baselineskip}
```

```
DATA              DECIMAL-POINT     DUPLICATES        EVERY
DATE              DECLARATIVES      DYNAMIC           EXCEPTION
DATE-COMPILED     DELETE            EGI               EXIT
DATE-WRITTEN      DELIMITED         ELSE              EXTEND
DAY               DELIMITER         EMI               FD
DE                DEPENDING         ENABLE            FILE
DEBUG-CONTENTS    DESCENDING        END               FILE-CONTROL
DEBUG-ITEM        DESTINATION       END-OF-PAGE       FILLER
DEBUG-LINE        DETAIL            ENTER             FINAL
DEBUG-NAME        DISABLE           ENVIRONMENT       FIRST
DEBUG-SUB-1       DISPLAY           EOP               FOOTING
DEBUG-SUB-2       DIVIDE            EQUAL             FOR
DEBUG-SUB-3       DIVISION          ERROR             FROM
DEBUGGING         DOWN              ESI
```

```{=latex}
\needspace{14\baselineskip}
```

```
GENERATE          IN                IS                LINAGE
GIVING            INDEX             JUST              LINAGE-COUNTER
GO                INDEXED           JUSTIFIED         LINE
GREATER           INDICATE          KEY               LINE-COUNTER
GROUP             INITIAL           LABEL             LINES
HEADING           INITIATE          LAST              LINKAGE
HIGH-VALUE        INPUT             LEADING           LOCK
HIGH-VALUES       INPUT-OUTPUT      LEFT              LOW-VALUE
I-O               INSPECT           LENGTH            LOW-VALUES
I-O-CONTROL       INSTALLATION      LESS
IDENTIFICATION    INTO              LIMIT
IF                INVALID           LIMITS
```

```{=latex}
\needspace{13\baselineskip}
```

```
MEMORY            NO                OPTIONAL          PICTURE
MERGE             NOT               OR                PLUS
MESSAGE           NUMBER            ORGANIZATION      POINTER
MODE              NUMERIC           OUTPUT            POSITION
MODULES           OBJECT-COMPUTER   OVERFLOW          POSITIVE
MOVE              OCCURS            PAGE              PRINTING
MULTIPLE          OF                PAGE-COUNTER      PROCEDURE
MULTIPLY          OFF               PERFORM           PROCEDURES
NATIVE            OMITTED           PF                PROCEED
NEGATIVE          ON                PH                PROGRAM
NEXT              OPEN              PIC               PROGRAM-ID
```

```{=latex}
\needspace{11\baselineskip}
```

```
QUEUE             REDEFINES         REPORT            REWRITE
QUOTE             REEL              REPORTING         RF
QUOTES            REFERENCES        REPORTS           RH
RANDOM            RELATIVE          RERUN             RIGHT
RD                RELEASE           RESERVE           ROUNDED
READ              REMAINDER         RESET             RUN
RECEIVE           REMOVAL           RETURN
RECORD            RENAMES           REVERSED
RECORDS           REPLACING         REWIND
```

```{=latex}
\needspace{12\baselineskip}
```

```
SAME              SEPARATE          SPACE             SUB-QUEUE-2
SD                SEQUENCE          SPACES            SUB-QUEUE-3
SEARCH            SEQUENTIAL        SPECIAL-NAMES     SUBTRACT
SECTION           SET               STANDARD          SUM
SECURITY          SIGN              STANDARD-1        SUPPRESS
SEGMENT           SIZE              START             SYMBOLIC
SEGMENT-LIMIT     SORT              STATUS            SYNC
SELECT            SORT-MERGE        STOP              SYNCHRONIZED
SEND              SOURCE            STRING
SENTENCE          SOURCE-COMPUTER   SUB-QUEUE-1
```

```{=latex}
\needspace{11\baselineskip}
```

```
TABLE             TIME              UP                WITH
TALLYING          TIMES             UPON              WORDS
TAPE              TO                USAGE             WORKING-STORAGE
TERMINAL          TOP               USE               WRITE
TERMINATE         TRAILING          USING             ZERO
TEXT              TYPE              VALUE             ZEROES
THAN              UNIT              VALUES            ZEROS
THROUGH           UNSTRING          VARYING
THRU              UNTIL             WHEN
```

`FILLER` is in the list, and stands where a data-name may (section
4.2).  The characters `+ - * / ** > < =` complete the standard's list.

## The words of IKFCBL00 {-}

COBC370 takes the parts of IBM's language listed in section 1.3, and
reserves IBM's words for them, as IKFCBL00 does:

```{=latex}
\needspace{10\baselineskip}
```

```
APPLY             CURRENT-DATE      NOTE              SORT-FILE-SIZE
CHANGED           EJECT             OTHERWISE         SORT-RETURN
COMP-1            EXAMINE           READY             TALLY
COMP-2            EXHIBIT           REMARKS           TIME-OF-DAY
COMP-3            GOBACK            RETURN-CODE       TRACE
COMPUTATIONAL-1   ID                SKIP1             TRACK-AREA
COMPUTATIONAL-2   NAMED             SKIP2             TRANSFORM
COMPUTATIONAL-3   NOMINAL           SKIP3
```

A program written for another compiler may use one of them as a
name.  `TALLY` is the likeliest, and must be renamed: it is the special
register `EXAMINE` sets, and a data item of that name would hide it.

IKFCBL00 reserves more words than these: those of its own features
that COBC370 does not take.  They are free in COBC370, which refuses
the features themselves by name where a program uses them (section
1.6).

## The words of COBOL-85 {-}

COBOL-85 reserved many words more, among them `TRUE`,
`FALSE`, `CONTENT`, `TEST`, `ORDER`, `CLASS`, `REPLACE` and `END-IF`.
A COBOL-74 program may use any of them as a name, and COBC370 lets it;
such a program needs changes before a COBOL-85 compiler will take it
(section 1.7).

```{.cobol .body .compile}
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TEST            PIC X(4) VALUE 'PASS'.
       01  CONTENT         PIC 9(3) VALUE 12.
       PROCEDURE DIVISION.
           DISPLAY TEST ' ' CONTENT.
           STOP RUN.
```
