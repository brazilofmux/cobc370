      * Conditions that skip an operand, each operand in its own 4K: all
      * 32 truth values, both ways to each join.
       IDENTIFICATION DIVISION.
       PROGRAM-ID. CONDFAR.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  P PIC X VALUE SPACE.
       01  FILL-P PIC X(4200).
       01  A PIC X VALUE SPACE.
       01  FILL-A PIC X(4200).
       01  B PIC S9(4) COMP VALUE 0.
       01  FILL-B PIC X(4200).
       01  L PIC X VALUE SPACE.
       01  FILL-L PIC X(4200).
       01  R PIC X VALUE SPACE.
       01  FILL-R PIC X(4200).
       01  T1.
           05  TE PIC X OCCURS 9000.
       01  T2.
           05  TN PIC S9(7) COMP-3 OCCURS 9000.
       01  I PIC S9(8) COMP.
       01  J PIC S9(8) COMP.
       01  K PIC 9(4).
       01  N PIC 9(4) VALUE 0.
       01  C1 PIC 9(6) VALUE 0.
       01  C2 PIC 9(6) VALUE 0.
       01  C3 PIC 9(6) VALUE 0.
       01  C4 PIC 9(6) VALUE 0.
       01  C5 PIC 9(6) VALUE 0.
       01  W PIC 9(6) VALUE 1.
       PROCEDURE DIVISION.
       MAIN-P.
           MOVE ALL 'NM' TO T1.
           PERFORM INIT-P VARYING I FROM 1 BY 1 UNTIL I > 9000.
           PERFORM ONE-P VARYING K FROM 0 BY 1 UNTIL K > 31.
           DISPLAY C1 ' ' C2 ' ' C3 ' ' C4 ' ' C5.
           STOP RUN.
       INIT-P.
           COMPUTE TN (I) = I - 4500.
       ONE-P.
           MOVE K TO N.
           MOVE 'N' TO P. MOVE 'N' TO A. MOVE 1 TO B. MOVE 'X' TO L.
           MOVE 'Y' TO R.
           MOVE 4501 TO I. MOVE 8001 TO J.
           IF N NOT < 16 MOVE 'Y' TO P SUBTRACT 16 FROM N.
           IF N NOT < 8 MOVE 'M' TO A SUBTRACT 8 FROM N ADD 1 TO J.
           IF N NOT < 4 MOVE 2 TO B SUBTRACT 4 FROM N ADD 1 TO I.
           IF N NOT < 2 MOVE 'Y' TO L SUBTRACT 2 FROM N.
           IF N NOT < 1 MOVE 'X' TO R.
           IF P = 'Y' AND (A = 'M' OR B = 2) AND L = R
               ADD W TO C1 DISPLAY 'C1 ' K.
           IF NOT (P = 'Y' AND A = 'M') AND (L = R OR B = 2)
               ADD W TO C2 DISPLAY 'C2 ' K.
           IF (P = 'Y' OR TN (I) = 1) AND (TE (J) = 'M' OR TN (I) = 2)
               AND TE (J) NOT = L
               ADD W TO C3 DISPLAY 'C3 ' K.
           IF NOT (P = 'Y' OR B = 2) OR (TN (I) > 1 AND TE (J) = 'M')
               MOVE TE (J) TO L ADD W TO C4 DISPLAY 'C4 ' K ' ' L.
           IF P = 'Y' AND B = 2 IF A = 'M' OR L = R ADD W TO C5
               ELSE SUBTRACT W FROM C5 ELSE ADD 10 TO C5.
           ADD W TO W.
           IF W > 500 MOVE 1 TO W.
