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

```
ACCEPT            DISPLAY           LOW-VALUES        RIGHT
ACCESS            DIVIDE            MEMORY            ROUNDED
ADD               DIVISION          MERGE             RUN
ADVANCING         DOWN              MESSAGE           SAME
AFTER             DUPLICATES        MODE              SD
ALL               DYNAMIC           MODULES           SEARCH
ALPHABETIC        EGI               MOVE              SECTION
ALSO              ELSE              MULTIPLE          SECURITY
ALTER             EMI               MULTIPLY          SEGMENT
ALTERNATE         ENABLE            NATIVE            SEGMENT-LIMIT
AND               END               NEGATIVE          SELECT
ARE               END-OF-PAGE       NEXT              SEND
AREA              ENTER             NO                SENTENCE
AREAS             ENVIRONMENT       NOT               SEPARATE
ASCENDING         EOP               NUMBER            SEQUENCE
ASSIGN            EQUAL             NUMERIC           SEQUENTIAL
AT                ERROR             OBJECT-COMPUTER   SET
AUTHOR            ESI               OCCURS            SIGN
BEFORE            EVERY             OF                SIZE
BLANK             EXCEPTION         OFF               SORT
BLOCK             EXIT              OMITTED           SORT-MERGE
BOTTOM            EXTEND            ON                SOURCE
BY                FD                OPEN              SOURCE-COMPUTER
CALL              FILE              OPTIONAL          SPACE
CANCEL            FILE-CONTROL      OR                SPACES
CD                FILLER            ORGANIZATION      SPECIAL-NAMES
CF                FINAL             OUTPUT            STANDARD
CH                FIRST             OVERFLOW          STANDARD-1
CHARACTER         FOOTING           PAGE              START
CHARACTERS        FOR               PAGE-COUNTER      STATUS
CLOCK-UNITS       FROM              PERFORM           STOP
CLOSE             GENERATE          PF                STRING
COBOL             GIVING            PH                SUB-QUEUE-1
CODE              GO                PIC               SUB-QUEUE-2
CODE-SET          GREATER           PICTURE           SUB-QUEUE-3
COLLATING         GROUP             PLUS              SUBTRACT
COLUMN            HEADING           POINTER           SUM
COMMA             HIGH-VALUE        POSITION          SUPPRESS
COMMUNICATION     HIGH-VALUES       POSITIVE          SYMBOLIC
COMP              I-O               PRINTING          SYNC
COMPUTATIONAL     I-O-CONTROL       PROCEDURE         SYNCHRONIZED
COMPUTE           IDENTIFICATION    PROCEDURES        TABLE
CONFIGURATION     IF                PROCEED           TALLYING
CONTAINS          IN                PROGRAM           TAPE
CONTROL           INDEX             PROGRAM-ID        TERMINAL
CONTROLS          INDEXED           QUEUE             TERMINATE
COPY              INDICATE          QUOTE             TEXT
CORR              INITIAL           QUOTES            THAN
CORRESPONDING     INITIATE          RANDOM            THROUGH
COUNT             INPUT             RD                THRU
CURRENCY          INPUT-OUTPUT      READ              TIME
DATA              INSPECT           RECEIVE           TIMES
DATE              INSTALLATION      RECORD            TO
DATE-COMPILED     INTO              RECORDS           TOP
DATE-WRITTEN      INVALID           REDEFINES         TRAILING
DAY               IS                REEL              TYPE
DE                JUST              REFERENCES        UNIT
DEBUG-CONTENTS    JUSTIFIED         RELATIVE          UNSTRING
DEBUG-ITEM        KEY               RELEASE           UNTIL
DEBUG-LINE        LABEL             REMAINDER         UP
DEBUG-NAME        LAST              REMOVAL           UPON
DEBUG-SUB-1       LEADING           RENAMES           USAGE
DEBUG-SUB-2       LEFT              REPLACING         USE
DEBUG-SUB-3       LENGTH            REPORT            USING
DEBUGGING         LESS              REPORTING         VALUE
DECIMAL-POINT     LIMIT             REPORTS           VALUES
DECLARATIVES      LIMITS            RERUN             VARYING
DELETE            LINAGE            RESERVE           WHEN
DELIMITED         LINAGE-COUNTER    RESET             WITH
DELIMITER         LINE              RETURN            WORDS
DEPENDING         LINE-COUNTER      REVERSED          WORKING-STORAGE
DESCENDING        LINES             REWIND            WRITE
DESTINATION       LINKAGE           REWRITE           ZERO
DETAIL            LOCK              RF                ZEROES
DISABLE           LOW-VALUE         RH                ZEROS
```

`FILLER` is in the list, and stands where a data-name may (section
4.2).  The characters `+ - * / ** > < =` complete the standard's list.

## The words of IKFCBL00 {-}

COBC370 takes the parts of IBM's language listed in section 1.3, and
reserves IBM's words for them, as IKFCBL00 does:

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
