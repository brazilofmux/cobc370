      * A group MOVE is alphanumeric whatever the receiver (II-75): the
      * characters from the left, space filled or cut on the right.
      * IKFCBL00 right-justifies into signed, COMP and COMP-3 items; the
      * standard has the one rule, and it is followed here.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. GRPNUM.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  G2.
           05  FILLER PIC X(2) VALUE 'AB'.
       01  G4.
           05  FILLER PIC X(4) VALUE '1234'.
       01  G8.
           05  FILLER PIC X(8) VALUE 'ABCDEFGH'.
       01  RB4.
           05  B4 PIC S9(4) COMP.
       01  RB9.
           05  B9 PIC S9(9) COMP.
       01  RP5.
           05  P5 PIC S9(5) COMP-3.
       01  RS5.
           05  S5 PIC S9(5).
       01  RN5.
           05  N5 PIC 9(5).
       01  RN12.
           05  N12 PIC 9(12).
       01  RV5.
           05  V5 PIC 9(3)V99.
       01  RE5.
           05  E5 PIC ZZ,ZZ9.99-.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE ALL '*' TO RB4.
           MOVE G2 TO B4.
           DISPLAY 'G2 B4 (' RB4 ')'.
           MOVE ALL '*' TO RB9.
           MOVE G2 TO B9.
           DISPLAY 'G2 B9 (' RB9 ')'.
           MOVE ALL '*' TO RP5.
           MOVE G2 TO P5.
           DISPLAY 'G2 P5 (' RP5 ')'.
           MOVE ALL '*' TO RS5.
           MOVE G2 TO S5.
           DISPLAY 'G2 S5 (' RS5 ')'.
           MOVE ALL '*' TO RN5.
           MOVE G2 TO N5.
           DISPLAY 'G2 N5 (' RN5 ')'.
           MOVE ALL '*' TO RN12.
           MOVE G2 TO N12.
           DISPLAY 'G2 N12 (' RN12 ')'.
           MOVE ALL '*' TO RV5.
           MOVE G2 TO V5.
           DISPLAY 'G2 V5 (' RV5 ')'.
           MOVE ALL '*' TO RE5.
           MOVE G2 TO E5.
           DISPLAY 'G2 E5 (' RE5 ')'.
           MOVE ALL '*' TO RB4.
           MOVE G4 TO B4.
           DISPLAY 'G4 B4 (' RB4 ')'.
           MOVE ALL '*' TO RB9.
           MOVE G4 TO B9.
           DISPLAY 'G4 B9 (' RB9 ')'.
           MOVE ALL '*' TO RP5.
           MOVE G4 TO P5.
           DISPLAY 'G4 P5 (' RP5 ')'.
           MOVE ALL '*' TO RS5.
           MOVE G4 TO S5.
           DISPLAY 'G4 S5 (' RS5 ')'.
           MOVE ALL '*' TO RN5.
           MOVE G4 TO N5.
           DISPLAY 'G4 N5 (' RN5 ')'.
           MOVE ALL '*' TO RN12.
           MOVE G4 TO N12.
           DISPLAY 'G4 N12 (' RN12 ')'.
           MOVE ALL '*' TO RV5.
           MOVE G4 TO V5.
           DISPLAY 'G4 V5 (' RV5 ')'.
           MOVE ALL '*' TO RE5.
           MOVE G4 TO E5.
           DISPLAY 'G4 E5 (' RE5 ')'.
           MOVE ALL '*' TO RB4.
           MOVE G8 TO B4.
           DISPLAY 'G8 B4 (' RB4 ')'.
           MOVE ALL '*' TO RB9.
           MOVE G8 TO B9.
           DISPLAY 'G8 B9 (' RB9 ')'.
           MOVE ALL '*' TO RP5.
           MOVE G8 TO P5.
           DISPLAY 'G8 P5 (' RP5 ')'.
           MOVE ALL '*' TO RS5.
           MOVE G8 TO S5.
           DISPLAY 'G8 S5 (' RS5 ')'.
           MOVE ALL '*' TO RN5.
           MOVE G8 TO N5.
           DISPLAY 'G8 N5 (' RN5 ')'.
           MOVE ALL '*' TO RN12.
           MOVE G8 TO N12.
           DISPLAY 'G8 N12 (' RN12 ')'.
           MOVE ALL '*' TO RV5.
           MOVE G8 TO V5.
           DISPLAY 'G8 V5 (' RV5 ')'.
           MOVE ALL '*' TO RE5.
           MOVE G8 TO E5.
           DISPLAY 'G8 E5 (' RE5 ')'.
           STOP RUN.
