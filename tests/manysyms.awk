BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYITEM."
    print "       DATA DIVISION."
    print "       WORKING-STORAGE SECTION."
    print "       01 DATA-ITEMS."
    for (i = 1; i <= count; i++)
        printf "          05 ITEM-%05d PIC X.\n", i
    print "       01 TEST-SWITCH PIC X VALUE 'B'."
    print "          88 SET-SWITCH VALUE 'A' 'B' 'C'."
    print "       PROCEDURE DIVISION."
    printf "           MOVE ITEM-%05d TO ITEM-00001\n", count
    print "           IF SET-SWITCH MOVE 0 TO RETURN-CODE."
    print "           GOBACK."
}
