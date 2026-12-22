BEGIN {
    print "       IDENTIFICATION DIVISION."
    printf "       PROGRAM-ID. %s.\n", pressure ? "CONPLACE" : "MANYBODY"
    if (pressure) {
        print "       DATA DIVISION."
        print "       WORKING-STORAGE SECTION."
        print "       01 TXT PIC X(240)."
        print "       01 TXT-HEAD REDEFINES TXT PIC X(6)."
        print "       01 WORK-AREA PIC X(5000)."
    }
    print "       PROCEDURE DIVISION."
    printf "           PERFORM P%04d\n", count
    if (pressure) {
        print "           IF TXT-HEAD NOT = 'TXT-24' GO TO FAILED."
        print "           DISPLAY 'CONPLACE PASS'"
    }
    print "           GOBACK."
    for (i = 1; i <= count; i++)
        printf "       P%04d.\n", i
    if (pressure)
        for (i = 1; i <= 24; i++)
            printf "           MOVE 'TXT-%02d' TO TXT\n", i
    print "           MOVE 0 TO RETURN-CODE."
    if (pressure) {
        print "       FAILED."
        print "           MOVE 8 TO RETURN-CODE."
    }
}
