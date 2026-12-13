# Segmentation

Segmentation let a program larger than the machine's memory run in
pieces: sections that are needed seldom could share storage, one
overlaying another, and be brought in when called for.  The program
gives each section a **segment-number**, and the compiler arranges the
overlays.

COBC370 accepts segmentation and keeps its rules, but overlays nothing:
every section stays in memory for the whole run.  On MVS a program
rarely needs overlays, since a region holds far more than a 1974
machine had.  What a program can see of segmentation is the state an
**independent segment** is in when it is entered, and COBC370 gives it
exactly as the standard says.

## Segment-numbers

```
section-name SECTION [segment-number].
```

A segment-number is an integer from 0 to 99.  A section without one is
in segment 0.  All sections with the same number form one **segment**,
and they need not be next to each other in the source.

| Segment-numbers | Kind | On entry |
|---|---|---|
| 0 to 49 | the **fixed portion** | in its last-used state |
| 50 to 99 | **independent** segments | in its initial state, mostly |

Sections in the DECLARATIVES must be in the fixed portion.  A
declarative section numbered 50 or more is warned of, and taken as
segment 0, as IKFCBL00 takes it.

The standard asks that a segmented program's Procedure Division be all
sections.  COBC370, like IKFCBL00, also accepts paragraphs before the
first section, in segment 0.

## SEGMENT-LIMIT

```
OBJECT-COMPUTER. computer-name
    [MEMORY SIZE integer {WORDS | CHARACTERS | MODULES}]
    [SEGMENT-LIMIT IS segment-number].
```

The fixed portion is in two parts.  Segments below the SEGMENT-LIMIT
are **permanent** and are never overlaid; those from the limit to 49
are **fixed overlayable**, which may be overlaid but always come back in
their last-used state.  Without the clause, all of 0 to 49 is
permanent.  The limit is an integer from 1 to 49.

Since COBC370 overlays nothing, SEGMENT-LIMIT changes nothing a program
does, and is checked and otherwise ignored.  Under IKFCBL00, it decides
which sections are overlaid, and a program then needs `PARM='OVLY'` on
its link-edit.

## The state of an independent segment

The state of a segment is the state of the ALTER statements in it: a
GO TO that an ALTER has changed is in its **last-used** state, and one
as written in the source is in its **initial** state.  Data is not part
of it: WORKING-STORAGE keeps its values however control moves.

An independent segment is in its initial state, its GO TOs as written,
when control reaches it from a section of another segment-number:

- by GO TO or PERFORM;
- by falling into it from the section before;
- or as a SORT or MERGE's input or output procedure.

It is in its last-used state when control returns to it: at the end of
a PERFORM from inside it, or after a CALL from it.  Transfers within a
segment don't change its state.

Since a GO TO in an independent segment goes back to its initial state
on every entry, an ALTER of it from another segment would be undone at
once.  The standard forbids it, and COBC370 refuses it, as IKFCBL00
does:

```{.cobol .body .refuse expect="may be altered only from its own segment"}
       PROCEDURE DIVISION.
       MAIN-LINE SECTION.
       START-UP.
           ALTER SWITCH TO PROCEED TO SECOND-TIME.
           PERFORM CHECK-SECTION.
           STOP RUN.
       CHECK-SECTION SECTION 60.
       SWITCH.
           GO TO FIRST-TIME.
       FIRST-TIME.
           DISPLAY 'FIRST'.
       SECOND-TIME.
           EXIT.
```

## An example

Each of the three sections below ALTERs its own GO TO the first time it
runs, so that later entries skip the first-time paragraph.  The main
line performs each twice, and then each once more.

```{.cobol .body .compile .run}
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370
           SEGMENT-LIMIT IS 20.
       PROCEDURE DIVISION.
       MAIN-LINE SECTION.
       START-UP.
           PERFORM PERMANENT-PART 2 TIMES.
           PERFORM OVERLAYABLE-PART 2 TIMES.
           PERFORM INDEPENDENT-PART 2 TIMES.
           PERFORM OVERLAYABLE-PART.
           PERFORM INDEPENDENT-PART.
           STOP RUN.
       PERMANENT-PART SECTION 10.
       P10.
           GO TO P10-FIRST.
       P10-FIRST.
           DISPLAY 'SEGMENT 10, FIRST TIME'.
           ALTER P10 TO PROCEED TO P10-AGAIN.
           GO TO P10-END.
       P10-AGAIN.
           DISPLAY 'SEGMENT 10, AGAIN'.
       P10-END.
           EXIT.
       OVERLAYABLE-PART SECTION 30.
       P30.
           GO TO P30-FIRST.
       P30-FIRST.
           DISPLAY 'SEGMENT 30, FIRST TIME'.
           ALTER P30 TO PROCEED TO P30-AGAIN.
           GO TO P30-END.
       P30-AGAIN.
           DISPLAY 'SEGMENT 30, AGAIN'.
       P30-END.
           EXIT.
       INDEPENDENT-PART SECTION 60.
       P60.
           GO TO P60-FIRST.
       P60-FIRST.
           DISPLAY 'SEGMENT 60, FIRST TIME'.
           ALTER P60 TO PROCEED TO P60-AGAIN.
           GO TO P60-END.
       P60-AGAIN.
           DISPLAY 'SEGMENT 60, AGAIN'.
       P60-END.
           EXIT.
```

```{.output}
SEGMENT 10, FIRST TIME
SEGMENT 10, AGAIN
SEGMENT 30, FIRST TIME
SEGMENT 30, AGAIN
SEGMENT 60, FIRST TIME
SEGMENT 60, FIRST TIME
SEGMENT 30, AGAIN
SEGMENT 60, FIRST TIME
```

Segment 10 is permanent and segment 30 fixed overlayable, under
SEGMENT-LIMIT IS 20, and both keep their ALTER.  Segment 60 is
independent: each PERFORM enters it from segment 0, and finds its GO TO
as written.  IKFCBL00, which really overlays segment 30 with segment 60
here, prints the same.

## Restrictions

The standard limits PERFORM and SORT ranges in a segmented program.
COBC370 does not check these; a program that keeps them is portable to
a compiler that overlays.

- A PERFORM's range is either all in the fixed portion, or all in one
  independent segment, apart from declaratives.  A PERFORM in an
  independent segment may reach only the fixed portion and its own
  segment.
- A SORT or MERGE's input and output procedures follow the same rule
  from the SORT or MERGE statement.
- A CALL may appear in any segment; an independent segment that calls
  is in its last-used state when the called program returns.
