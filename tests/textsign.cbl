      * An integer literal against text is its digits, the sign dropped
      * (II-42, by the MOVE rule).
       IDENTIFICATION DIVISION.
       PROGRAM-ID. TEXTSIGN.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  THREE-BYTES PIC X(3) VALUE '001'.
       01  TWO-ROWS.
           05  N2 PIC 99 OCCURS 2.
       PROCEDURE DIVISION.
       MAIN-P.
           IF THREE-BYTES = +001 DISPLAY 'PLUS EQUAL'.
           IF THREE-BYTES = -001 DISPLAY 'MINUS EQUAL'.
           IF THREE-BYTES < +002 DISPLAY 'LESS'.
           IF THREE-BYTES NOT = +1 DISPLAY 'ONE DIGIT IS NOT THREE'.
           MOVE 7 TO N2 (1) N2 (2).
           IF N2 (1) = N2 (2) DISPLAY 'ROWS EQUAL'.
           IF N2 (2) = '07' DISPLAY 'ROW AND TEXT EQUAL'.
           STOP RUN.
