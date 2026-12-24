      * An item with its own OCCURS: a store touches one element, and an
      * ADD keeps its direct sender when the table and the subscript are
      * each in another 4K.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. OCCELEM.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  Z6 PIC 9(6) VALUE 1234.
       01  Q5 PIC S9(5)V99 COMP-3 VALUE -12.34.
       01  SMALL-EDIT.
           05  SE PIC ZZ,ZZ9 OCCURS 2.
           05  SE-GUARD PIC X(6) VALUE 'GUARD1'.
       01  STAR-EDIT.
           05  AE PIC **,***.** OCCURS 3.
           05  AE-GUARD PIC X(9) VALUE 'GUARD2222'.
       01  FLOAT-EDIT.
           05  FE PIC $$,$$9.99- OCCURS 40.
           05  FE-GUARD PIC X(10) VALUE 'GUARD33333'.
       01  HALVES.
           05  H2 PIC S9(4) COMP OCCURS 2.
           05  H2-GUARD PIC S9(4) COMP VALUE +77.
       01  P-FAR PIC S9(7) COMP-3 VALUE +5.
       01  FILLER-1 PIC X(4100).
       01  P-TABLE.
           05  PT PIC S9(7) COMP-3 OCCURS 4.
       01  FILLER-2 PIC X(4100).
       01  N PIC S9(4) COMP VALUE +2.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE ALL 'X' TO SMALL-EDIT.
           MOVE 'GUARD1' TO SE-GUARD.
           MOVE Z6 TO SE (1).
           DISPLAY SMALL-EDIT.
           MOVE Z6 TO SE (N).
           DISPLAY SMALL-EDIT.
           ADD 1 Z6 GIVING SE (1).
           DISPLAY SMALL-EDIT.
           MOVE ALL 'X' TO STAR-EDIT.
           MOVE 'GUARD2222' TO AE-GUARD.
           MOVE Q5 TO AE (N).
           DISPLAY STAR-EDIT.
           MOVE ZERO TO AE (3).
           DISPLAY STAR-EDIT.
           MOVE ALL 'X' TO FLOAT-EDIT.
           MOVE 'GUARD33333' TO FE-GUARD.
           MOVE Q5 TO FE (N).
           DISPLAY FE (1) FE (2) FE (3).
           MULTIPLY Z6 BY 2 GIVING FE (40).
           DISPLAY FE (40) FE-GUARD.
           MOVE 1 TO H2 (1).
           MOVE 12 TO H2 (N).
           DISPLAY H2 (1) ' ' H2 (2) ' ' H2-GUARD.
           MOVE ZERO TO H2 (1).
           DISPLAY H2 (1) ' ' H2 (2) ' ' H2-GUARD.
           MOVE 100 TO PT (1) PT (2) PT (3) PT (4).
           ADD P-FAR TO PT (N).
           SUBTRACT P-FAR FROM PT (3).
           DISPLAY PT (1) ' ' PT (2) ' ' PT (3) ' ' PT (4).
           STOP RUN.
