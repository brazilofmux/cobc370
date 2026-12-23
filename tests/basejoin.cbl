       IDENTIFICATION DIVISION.
       PROGRAM-ID. BASEJOIN.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01  PROBE-DATA.
           05 READ-MODE PIC X VALUE 'M'.
           05 LEFT-ID PIC 9 VALUE 7.
           05 OUTCOME PIC X.
           05 FILLER PIC X(4093).
           05 PRESENT-FLAG PIC X VALUE 'Y'.
           05 WRONG-ID PIC 9 VALUE 3.
           05 FILLER PIC X(4094).
           05 ALT-CHECK PIC 9 VALUE 2.
           05 RIGHT-ID PIC 9 VALUE 7.
       PROCEDURE DIVISION.
       MAIN-LOGIC.
           PERFORM CHECK-OR.
           IF OUTCOME NOT = 'Y' GO TO FAILED.
           MOVE 7 TO WRONG-ID.
           MOVE 3 TO RIGHT-ID.
           PERFORM CHECK-OR.
           IF OUTCOME NOT = 'N' GO TO FAILED.
           MOVE 3 TO WRONG-ID.
           MOVE 7 TO RIGHT-ID.
           MOVE 'C' TO READ-MODE.
           PERFORM CHECK-OR.
           IF OUTCOME NOT = 'Y' GO TO FAILED.
           MOVE 1 TO ALT-CHECK.
           PERFORM CHECK-OR.
           IF OUTCOME NOT = 'N' GO TO FAILED.
           PERFORM CHECK-AND.
           IF OUTCOME NOT = 'Y' GO TO FAILED.
           MOVE 'M' TO READ-MODE.
           MOVE 2 TO ALT-CHECK.
           PERFORM CHECK-AND.
           IF OUTCOME NOT = 'N' GO TO FAILED.
           DISPLAY 'BASEJOIN PASS'.
           MOVE 0 TO RETURN-CODE.
           STOP RUN.
       FAILED.
           DISPLAY 'BASEJOIN FAIL'.
           MOVE 12 TO RETURN-CODE.
           STOP RUN.
       CHECK-OR.
           IF PRESENT-FLAG = 'Y'
               AND (READ-MODE = 'M' OR ALT-CHECK = 2)
               AND LEFT-ID = RIGHT-ID
               MOVE 'Y' TO OUTCOME
           ELSE
               MOVE 'N' TO OUTCOME.
       CHECK-AND.
           IF PRESENT-FLAG = 'Y'
               AND NOT (READ-MODE = 'M' AND ALT-CHECK = 2)
               AND LEFT-ID = RIGHT-ID
               MOVE 'Y' TO OUTCOME
           ELSE
               MOVE 'N' TO OUTCOME.
