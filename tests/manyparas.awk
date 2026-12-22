BEGIN {
    print "       IDENTIFICATION DIVISION."
    print "       PROGRAM-ID. MANYBODY."
    print "       PROCEDURE DIVISION."
    printf "           PERFORM P%04d\n", count
    print "           GOBACK."
    for (i = 1; i <= count; i++)
        printf "       P%04d.\n", i
    print "           MOVE 0 TO RETURN-CODE."
}
