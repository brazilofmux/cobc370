      * An alphanumeric item moved to a numeric one is an unsigned
      * integer (II-75): its digits, aligned at the decimal point and
      * truncated to the receiving PICTURE.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. TEXTNUM.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  X8 PIC X(8) VALUE '00127384'.
       01  X3 PIC X(3) VALUE '789'.
       01  XZ PIC X(4) VALUE '1A2B'.
       01  XB PIC X(4) VALUE ' 12 '.
       01  X20 PIC X(20) VALUE '12345678901234567890'.
       01  FILLER-1 PIC X(4100).
       01  XT.
           05  XE PIC X(8) OCCURS 3.
       01  FILLER-2 PIC X(4100).
       01  I PIC S9(4) COMP VALUE +2.
       01  B4 PIC S9(4) COMP.
       01  B9 PIC S9(9) COMP.
       01  P5 PIC S9(5) COMP-3.
       01  S5 PIC S9(5).
       01  N5 PIC 9(5).
       01  N12 PIC 9(12).
       01  V5 PIC 9(3)V99.
       01  E5 PIC ZZ,ZZ9.99-.
       01  ET.
           05  EE PIC Z(8)9 OCCURS 2.
           05  E-GUARD PIC X(5) VALUE 'GUARD'.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE X8 TO B4.
           DISPLAY 'X8 B4 (' B4 ')'.
           MOVE X8 TO B9.
           DISPLAY 'X8 B9 (' B9 ')'.
           MOVE X8 TO P5.
           DISPLAY 'X8 P5 (' P5 ')'.
           MOVE X8 TO S5.
           DISPLAY 'X8 S5 (' S5 ')'.
           MOVE X8 TO N5.
           DISPLAY 'X8 N5 (' N5 ')'.
           MOVE X8 TO N12.
           DISPLAY 'X8 N12 (' N12 ')'.
           MOVE X8 TO V5.
           DISPLAY 'X8 V5 (' V5 ')'.
           MOVE X8 TO E5.
           DISPLAY 'X8 E5 (' E5 ')'.
           MOVE X3 TO B4.
           DISPLAY 'X3 B4 (' B4 ')'.
           MOVE X3 TO B9.
           DISPLAY 'X3 B9 (' B9 ')'.
           MOVE X3 TO P5.
           DISPLAY 'X3 P5 (' P5 ')'.
           MOVE X3 TO S5.
           DISPLAY 'X3 S5 (' S5 ')'.
           MOVE X3 TO N5.
           DISPLAY 'X3 N5 (' N5 ')'.
           MOVE X3 TO N12.
           DISPLAY 'X3 N12 (' N12 ')'.
           MOVE X3 TO V5.
           DISPLAY 'X3 V5 (' V5 ')'.
           MOVE X3 TO E5.
           DISPLAY 'X3 E5 (' E5 ')'.
           MOVE XZ TO B4.
           DISPLAY 'XZ B4 (' B4 ')'.
           MOVE XZ TO B9.
           DISPLAY 'XZ B9 (' B9 ')'.
           MOVE XZ TO P5.
           DISPLAY 'XZ P5 (' P5 ')'.
           MOVE XZ TO S5.
           DISPLAY 'XZ S5 (' S5 ')'.
           MOVE XZ TO N5.
           DISPLAY 'XZ N5 (' N5 ')'.
           MOVE XZ TO N12.
           DISPLAY 'XZ N12 (' N12 ')'.
           MOVE XZ TO V5.
           DISPLAY 'XZ V5 (' V5 ')'.
           MOVE XZ TO E5.
           DISPLAY 'XZ E5 (' E5 ')'.
           MOVE XB TO E5.
           DISPLAY 'XB E5 (' E5 ')'.
           MOVE X20 TO N12.
           DISPLAY 'X20 N12 (' N12 ')'.
           MOVE X20 TO P5.
           DISPLAY 'X20 P5 (' P5 ')'.
           MOVE '000000010012738499999999' TO XT.
           MOVE XE (I) TO B9.
           DISPLAY 'XE B9 (' B9 ')'.
           MOVE XE (I) TO P5.
           DISPLAY 'XE P5 (' P5 ')'.
           MOVE XE (I) TO EE (1) EE (I).
           DISPLAY 'XE EE (' ET ')'.
           DISPLAY 'X8 (' X8 ')'.
           STOP RUN.
