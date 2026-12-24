       IDENTIFICATION DIVISION.
       PROGRAM-ID. BIGLOCAL.
       ENVIRONMENT DIVISION.
       CONFIGURATION SECTION.
       SOURCE-COMPUTER. IBM-370.
       OBJECT-COMPUTER. IBM-370.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  TOT             PIC S9(9) COMP VALUE +0.
       01  WANT            PIC S9(9) COMP VALUE +0.
       01  K               PIC S9(4) COMP VALUE +0.
       01  PGM             PIC X(8) VALUE 'IEFBR14'.
       01  SHOW            PIC Z(8)9.
       01  A               PIC S9(9) COMP VALUE +0.
       01  F               PIC X.
       PROCEDURE DIVISION.
       MAIN-P.
           PERFORM P001 THRU P040-X.
           IF TOT = 1647
               PERFORM P001 THRU P001-X
               PERFORM P002 THRU P002-X
               PERFORM P003 THRU P003-X
               PERFORM P004 THRU P004-X
               PERFORM P005 THRU P005-X
               PERFORM P006 THRU P006-X
               PERFORM P007 THRU P007-X
               PERFORM P008 THRU P008-X
               PERFORM P009 THRU P009-X
               PERFORM P010 THRU P010-X
               PERFORM P011 THRU P011-X
               PERFORM P012 THRU P012-X
               PERFORM P013 THRU P013-X
               PERFORM P014 THRU P014-X
               PERFORM P015 THRU P015-X
               PERFORM P016 THRU P016-X
               PERFORM P017 THRU P017-X
               PERFORM P018 THRU P018-X
               PERFORM P019 THRU P019-X
               PERFORM P020 THRU P020-X
               PERFORM P021 THRU P021-X
               PERFORM P022 THRU P022-X
               PERFORM P023 THRU P023-X
               PERFORM P024 THRU P024-X
               PERFORM P025 THRU P025-X
               PERFORM P026 THRU P026-X
               PERFORM P027 THRU P027-X
               PERFORM P028 THRU P028-X
               PERFORM P029 THRU P029-X
               PERFORM P030 THRU P030-X
           ELSE MOVE 1 TO WANT.
           PERFORM CALLER 2 TIMES.
           MOVE TOT TO SHOW.
           DISPLAY 'TOTAL ' SHOW.
           MOVE A TO SHOW.
           DISPLAY 'CALLS ' SHOW.
           IF TOT = 2622 AND WANT = 0 AND K = 4 DISPLAY 'BIGLOCAL PASS'
           ELSE DISPLAY 'BIGLOCAL FAILED'.
           STOP RUN.
       CALLER.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
           CALL PGM USING
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW
               TOT A K PGM WANT SHOW F TOT A K PGM SHOW.
           ADD 1 TO A.
       TICK.
           ADD 1 TO TOT.
       P001.
           ADD 1 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P001.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 1 TO TOT.
       P001-X.
           ADD 1 TO TOT.
       P002.
           ADD 2 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P002.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 2 TO TOT.
       P002-X.
           ADD 1 TO TOT.
       P003.
           ADD 3 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P003.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P003-X.
           ADD 3 TO TOT.
       P003-X.
           ADD 1 TO TOT.
       P004.
           ADD 4 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P004.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 4 TO TOT.
       P004-X.
           ADD 1 TO TOT.
       P005.
           ADD 5 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P005.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 5 TO TOT.
       P005-X.
           ADD 1 TO TOT.
       P006.
           ADD 6 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P006.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P006-X.
           ADD 6 TO TOT.
       P006-X.
           ADD 1 TO TOT.
       P007.
           ADD 7 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P007.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 7 TO TOT.
       P007-X.
           ADD 1 TO TOT.
       P008.
           ADD 8 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P008.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 8 TO TOT.
       P008-X.
           ADD 1 TO TOT.
       P009.
           ADD 9 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P009.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P009-X.
           ADD 9 TO TOT.
       P009-X.
           ADD 1 TO TOT.
       P010.
           ADD 10 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P010.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 10 TO TOT.
       P010-X.
           ADD 1 TO TOT.
       P011.
           ADD 11 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P011.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 11 TO TOT.
       P011-X.
           ADD 1 TO TOT.
       P012.
           ADD 12 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P012.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P012-X.
           ADD 12 TO TOT.
       P012-X.
           ADD 1 TO TOT.
       P013.
           ADD 13 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P013.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 13 TO TOT.
       P013-X.
           ADD 1 TO TOT.
       P014.
           ADD 14 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P014.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 14 TO TOT.
       P014-X.
           ADD 1 TO TOT.
       P015.
           ADD 15 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P015.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P015-X.
           ADD 15 TO TOT.
       P015-X.
           ADD 1 TO TOT.
       P016.
           ADD 16 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P016.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 16 TO TOT.
       P016-X.
           ADD 1 TO TOT.
       P017.
           ADD 17 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P017.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 17 TO TOT.
       P017-X.
           ADD 1 TO TOT.
       P018.
           ADD 18 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P018.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P018-X.
           ADD 18 TO TOT.
       P018-X.
           ADD 1 TO TOT.
       P019.
           ADD 19 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P019.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 19 TO TOT.
       P019-X.
           ADD 1 TO TOT.
       P020.
           ADD 20 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P020.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 20 TO TOT.
       P020-X.
           ADD 1 TO TOT.
       P021.
           ADD 21 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P021.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P021-X.
           ADD 21 TO TOT.
       P021-X.
           ADD 1 TO TOT.
       P022.
           ADD 22 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P022.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 22 TO TOT.
       P022-X.
           ADD 1 TO TOT.
       P023.
           ADD 23 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P023.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 23 TO TOT.
       P023-X.
           ADD 1 TO TOT.
       P024.
           ADD 24 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P024.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P024-X.
           ADD 24 TO TOT.
       P024-X.
           ADD 1 TO TOT.
       P025.
           ADD 25 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P025.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 25 TO TOT.
       P025-X.
           ADD 1 TO TOT.
       P026.
           ADD 26 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P026.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 26 TO TOT.
       P026-X.
           ADD 1 TO TOT.
       P027.
           ADD 27 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P027.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P027-X.
           ADD 27 TO TOT.
       P027-X.
           ADD 1 TO TOT.
       P028.
           ADD 28 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P028.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 28 TO TOT.
       P028-X.
           ADD 1 TO TOT.
       P029.
           ADD 29 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P029.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 29 TO TOT.
       P029-X.
           ADD 1 TO TOT.
       P030.
           ADD 30 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P030.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P030-X.
           ADD 30 TO TOT.
       P030-X.
           ADD 1 TO TOT.
       P031.
           ADD 31 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P031.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 31 TO TOT.
       P031-X.
           ADD 1 TO TOT.
       P032.
           ADD 32 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P032.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 32 TO TOT.
       P032-X.
           ADD 1 TO TOT.
       P033.
           ADD 33 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P033.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P033-X.
           ADD 33 TO TOT.
       P033-X.
           ADD 1 TO TOT.
       P034.
           ADD 34 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P034.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 34 TO TOT.
       P034-X.
           ADD 1 TO TOT.
       P035.
           ADD 35 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P035.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 35 TO TOT.
       P035-X.
           ADD 1 TO TOT.
       P036.
           ADD 36 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P036.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P036-X.
           ADD 36 TO TOT.
       P036-X.
           ADD 1 TO TOT.
       P037.
           ADD 37 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P037.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 37 TO TOT.
       P037-X.
           ADD 1 TO TOT.
       P038.
           ADD 38 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P038.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 38 TO TOT.
       P038-X.
           ADD 1 TO TOT.
       P039.
           ADD 39 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P039.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           GO TO P039-X.
           ADD 39 TO TOT.
       P039-X.
           ADD 1 TO TOT.
       P040.
           ADD 40 TO TOT.
           PERFORM TICK 3 TIMES.
           PERFORM TICK VARYING K FROM 1 BY 1 UNTIL K > 3.
           IF TOT < 0 GO TO P040.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           MOVE 'A' TO F. MOVE 'B' TO F. MOVE 'C' TO F. MOVE 'D' TO F.
           ADD 40 TO TOT.
       P040-X.
           ADD 1 TO TOT.
