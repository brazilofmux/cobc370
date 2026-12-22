BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. HALFPOOL."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 ITEM-INDEX PIC 9 VALUE 2."
    print "       01 POOL-BUFFER."
    for (i = 1; i <= count; i++) {
        printf "          05 ITEM-%03d OCCURS 2 TIMES.\n", i
        printf "             10 MARK-%03d PIC X.\n", i
        printf "             10 FILLER PIC X(%d).\n", i
    }
    print "       PROCEDURE DIVISION."
    printf "           MOVE 'A' TO MARK-%03d (1).\n", count
    for (i = 1; i <= count; i++)
        printf "           MOVE 'Z' TO MARK-%03d (ITEM-INDEX).\n", i
    printf "           IF MARK-%03d (1) NOT = 'A' GO TO FAILED.\n", count
    printf "           IF MARK-%03d (2) NOT = 'Z' GO TO FAILED.\n", count
    print "           DISPLAY 'HALFPOOL PASS'"
    print "           MOVE 0 TO RETURN-CODE"
    print "           STOP RUN."
    print "       FAILED."
    print "           MOVE 12 TO RETURN-CODE"
    print "           STOP RUN."
}
