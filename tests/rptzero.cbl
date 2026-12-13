       IDENTIFICATION DIVISION.
       PROGRAM-ID. RPTZERO.
      * VALUE ZERO in a numeric or numeric-edited report field is the
      * number, moved into the field: IKFCBL00 edits it by the PICTURE
      * (ZZ9 prints "  0", $$9.99 " $0.00", ZZZ spaces) and gives S999
      * the sign of +0 ("00{"). An alphanumeric field is filled. The
      * expected output is IKFCBL00's, measured on TK5.
       ENVIRONMENT DIVISION.
       INPUT-OUTPUT SECTION.
       FILE-CONTROL.
           SELECT PRINT-FILE ASSIGN TO UT-S-PROUT.
       DATA DIVISION.
       FILE SECTION.
       FD  PRINT-FILE
           LABEL RECORDS ARE OMITTED
           REPORT IS ZR.
       REPORT SECTION.
       RD  ZR.
       01  ZL TYPE DETAIL LINE PLUS 1.
           05  COLUMN 1        PIC X     VALUE '['.
           05  COLUMN 2        PIC ZZ9   VALUE ZERO.
           05  COLUMN 5        PIC X     VALUE '|'.
           05  COLUMN 6        PIC 999   VALUE ZERO.
           05  COLUMN 9        PIC X     VALUE '|'.
           05  COLUMN 10       PIC X(3)  VALUE ZERO.
           05  COLUMN 13       PIC X     VALUE '|'.
           05  COLUMN 14       PIC $$9.99 VALUE ZERO.
           05  COLUMN 20       PIC X     VALUE '|'.
           05  COLUMN 21       PIC ZZZ   VALUE ZERO.
           05  COLUMN 24       PIC X     VALUE '|'.
           05  COLUMN 25       PIC ZZ9   VALUE ALL '5'.
           05  COLUMN 28       PIC X     VALUE ']'.
       01  ZM TYPE DETAIL LINE PLUS 1.
           05  COLUMN 1        PIC X     VALUE '['.
           05  COLUMN 2        PIC S999  VALUE ZERO.
           05  COLUMN 5        PIC X     VALUE '|'.
           05  COLUMN 6        PIC ZZ9   VALUE ZEROS.
           05  COLUMN 9        PIC X     VALUE '|'.
           05  COLUMN 10       PIC ZZ9   VALUE ZERO BLANK WHEN ZERO.
           05  COLUMN 13       PIC X     VALUE '|'.
           05  COLUMN 14       PIC +ZZ9  VALUE ZERO.
           05  COLUMN 18       PIC X     VALUE '|'.
           05  COLUMN 19       PIC ZZ9CR VALUE ZERO.
           05  COLUMN 24       PIC X     VALUE '|'.
           05  COLUMN 25       PIC **9.9 VALUE ZERO.
           05  COLUMN 30       PIC X     VALUE ']'.
       PROCEDURE DIVISION.
           OPEN OUTPUT PRINT-FILE.
           INITIATE ZR.
           GENERATE ZL.
           GENERATE ZM.
           TERMINATE ZR.
           CLOSE PRINT-FILE.
           STOP RUN.
