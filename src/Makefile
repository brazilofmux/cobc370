# cobc370 -- COBOL cross-compiler for MVS 3.8j.
# Named to avoid colliding with GnuCOBOL's cobc, which is the oracle.
CFLAGS = -O2 -Wall -Wextra

# picture_scan.c is generated but committed, so the compiler builds without
# ragel installed. Regenerate with `make ragel` after editing picture.rl.
cobc370: cobc370.c picture.c picture_scan.c picture.h
	$(CC) $(CFLAGS) -I. -o $@ cobc370.c picture.c picture_scan.c $(LDFLAGS)

ragel: picture.rl
	ragel -G2 -o picture_scan.c picture.rl

T=../tests
test: cobc370
	./cobc370 $(T)/stoprun.cbl -o $(T)/stoprun.asm
	./cobc370 $(T)/hello.cbl   -o $(T)/hello.asm
	./cobc370 $(T)/arith.cbl   -o $(T)/arith.asm
	./cobc370 $(T)/compute.cbl -o $(T)/compute.asm
	./cobc370 $(T)/grpperf.cbl -o $(T)/grpperf.asm
	./cobc370 $(T)/iftest.cbl  -o $(T)/iftest.asm
	./cobc370 $(T)/filetest.cbl -o $(T)/filetest.asm
	./cobc370 $(T)/occtest.cbl -o $(T)/occtest.asm
	./cobc370 $(T)/edtest.cbl  -o $(T)/edtest.asm
	./cobc370 $(T)/perftest.cbl -o $(T)/perftest.asm
	./cobc370 $(T)/rpttest.cbl -o $(T)/rpttest.asm
	./cobc370 $(T)/link1st.cbl -o $(T)/link1st.asm
	./cobc370 $(T)/nextsent.cbl -o $(T)/nextsent.asm
	./cobc370 $(T)/dup88.cbl -o $(T)/dup88.asm
	./cobc370 $(T)/pgroup.cbl -o $(T)/pgroup.asm
	./cobc370 $(T)/gusage.cbl -o $(T)/gusage.asm
	./cobc370 $(T)/ucomp.cbl -o $(T)/ucomp.asm
	./cobc370 $(T)/bwzdisp.cbl -o $(T)/bwzdisp.asm
	./cobc370 $(T)/dline.cbl -o $(T)/dline.asm
	./cobc370 $(T)/use77.cbl -o $(T)/use77.asm
	./cobc370 $(T)/exitonly.cbl -o $(T)/exitonly.asm
	./cobc370 $(T)/callsub.cbl -o $(T)/callsub.asm
	./cobc370 $(T)/sub2dif.cbl -o $(T)/sub2dif.asm
	./cobc370 $(T)/movelit.cbl -o $(T)/movelit.asm
	./cobc370 $(T)/cdcopy.cbl -o $(T)/cdcopy.asm -I $(T)
	@echo "--- column 72 is the continuation flag, not spare room ---"
	@# A statement must stop at column 71. A line reaching column 72 is only
	@# legal when that column holds the deliberate X of a continued statement;
	@# anything else makes the assembler read the next line as a continuation
	@# and report IFO026. Checking >72 misses this by exactly one column.
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/commentcard.cbl -o "$$f" && \
	 awk 'length($$0)>72 || (length($$0)==72 && \
	     (substr($$0,1,1)=="*" || substr($$0,72,1)!="X")) \
	     { print; bad=1 } END { exit bad }' $(T)/*.asm "$$f"
	@echo "--- STOP RUN alone must not drag in the runtime ---"
	@! grep -q 'COBRT' $(T)/stoprun.asm || (echo "runtime emitted needlessly"; exit 1)
	@echo "--- P occupies no storage: a group PIC 9(3)PP is three bytes ---"
	@grep -q "CL3'123'" $(T)/pgroup.asm || (echo "PGROUP layout wrong"; exit 1)
	@echo "--- group USAGE COMP-3 is inherited ---"
	@grep -q 'COMP-3' $(T)/gusage.asm || (echo "GUSAGE not packed"; exit 1)
	@echo "--- unaligned COMP goes through DWK, not LH on the field ---"
	@grep -q 'not on its boundary' $(T)/ucomp.asm || (echo "UCOMP still uses LH on an odd offset"; exit 1)
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/unesub.cbl -o "$$f" && \
	 grep -q 'LH .*6,DWK.*subscript' "$$f" && \
	 grep -q 'L .*6,DWK.*subscript' "$$f"
	@echo "--- BLANK WHEN ZERO skips the UNPK when the value is zero ---"
	@grep -q 'then spaces' $(T)/bwzdisp.asm || (echo "BWZDISP missing space fill"; exit 1)
	@echo "--- unsigned sign fixups reach the low byte across a base window ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/zonecross.cbl -o "$$f" && \
	 grep -q "OI *7(6),X'F0'" "$$f" && \
	 grep -q "OI *3(6),X'0F'" "$$f"
	@echo "--- unsigned DISPLAY integers compare to text as character data ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/mixedcmp.cbl -o "$$f" && \
	 grep -q "CL2'3 '" "$$f" && \
	 grep -q 'CLC .*spaces against the literal' "$$f"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/mixfield.cbl -o "$$f" && \
	 grep -q 'CLC *0(8,6),0(7).*alphanumeric compare' "$$f" && \
	 grep -q "CLC .*the longer one's tail against spaces" "$$f"
	@echo "--- a D in column 7 is a comment ---"
	@! grep -q "DEBUG" $(T)/dline.asm || (echo "DLINE compiled a debugging line"; exit 1)
	@echo "--- LINKAGE references select their parameter and 4K window ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/linkwindow.cbl -o "$$f" && \
	 grep -q 'USING LS0000+4096,' "$$f" && \
	 grep -q 'USING LS0000+8192,' "$$f" && \
	 grep -q 'USING LS0001+4096,' "$$f"
	@echo "--- long alphanumeric pairs use CLCL with a space pad ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/longcmp.cbl -o "$$f" && \
	 test "$$(grep -c 'CLCL *2,4' "$$f")" -eq 8 && \
	 grep -q '5,257.*right length' "$$f" && \
	 grep -q 'SLL *0,24.*pad byte' "$$f"
	@echo "--- long fixed fields compare against the literal's unpadded bytes ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/longcmptext.cbl -o "$$f" && \
	 test "$$(grep -c 'CLCL *2,4' "$$f")" -eq 9 && \
	 grep -q '5,1.*right length' "$$f" && \
	 grep -q '5,2.*right length' "$$f"
	@echo "--- a 40-character MOVE literal is stored whole ---"
	@grep -q "CL40'BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB'" $(T)/movelit.asm \
	    || (echo "MOVELIT constant truncated"; exit 1)
	@echo "--- both short-circuit joins reload the data bases before comparing ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/basejoin.cbl -o "$$f" && \
	 awk '/^L[0-9]+[[:space:]]+DS[[:space:]]+0H/ { loads = 0 } \
	      /^[[:space:]]+L[[:space:]]+[89],BL/ { ++loads } \
	      /CLC .*unsigned zoned/ { if (loads != 2) exit 1; ++joins } \
	      END { if (joins != 2) exit 1 }' "$$f"
	@echo "--- elementary alphanumeric MOVEs retain the low-order display digits ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/alphnarr.cbl -o "$$f" && \
	 grep -q 'MVC *0(6,1),D[0-9][0-9]*+2 .*alphanumeric into a numeric item' "$$f" && \
	 test "$$(grep -c 'MVC *0(6,1),2(7) .*alphanumeric into a numeric item' "$$f")" -eq 2 && \
	 grep -q 'MVC *0(6,1),3(7) .*alphanumeric into a numeric item' "$$f"
	@echo "--- an indexed zoned MOVE keeps its direct sender addressable ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/zonedmvc.cbl -o "$$f" && \
	 awk '/MVC +0\(1,6\),D0000/ { valid = prev ~ /USING WSC0000,/ } \
	      { prev = $$0 } END { exit !valid }' "$$f"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/zonedwidth.cbl -o "$$f" && \
	 awk '/MVC +D0000\+2\(6\),0\(7\)/ { wider = prev ~ /USING WSC0000,/ } \
	      /MVC +0\(6,6\),D0001\+2/ { narrower = prev ~ /USING WSC0000,/ } \
	      { prev = $$0 } END { exit !(wider && narrower) }' "$$f"
	@echo "--- a MOVE pads past one MVC and past one displacement ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/movepad.cbl -o "$$f" && \
	 grep -q '15,16.*number of 256-byte pieces' "$$f" && \
	 grep -q '1(256,1),0(1).*propagate the space' "$$f" && \
	 grep -q '1(1,1),0(1).*fill the last piece' "$$f"
	@echo "--- short literals MOVE into wide direct and indexed fields ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/movewide.cbl -o "$$f" && \
	 test "$$(grep -c 'MVC *0(4,1),.*copy only the literal bytes' "$$f")" -eq 2 && \
	 grep -q '1(252,1),0(1).*fill the last piece' "$$f" && \
	 grep -q '15,16.*number of 256-byte pieces' "$$f"
	@echo "--- a field MOVE pads across a base window ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/padbase.cbl -o "$$f" && \
	 test "$$(grep -c 'MVI .*seed the space fill' "$$f")" -eq 2 && \
	 test "$$(grep -c 'MVI .*space fill the remainder' "$$f")" -eq 1
	@echo "--- literal integers retain their written digits in text comparisons ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/inttext.cbl -o "$$f" && \
	 grep -q "CL8'95000000'" "$$f" && \
	 grep -q "CL4'0   '" "$$f" && \
	 grep -q "CL4'0000'" "$$f" && \
	 grep -q "CL3'001'" "$$f"
	@echo "--- bad input must be rejected, not silently accepted ---"
	@# Assert a nonzero exit rather than matching wording, and use fixtures
	@# that cannot become valid as coverage grows: an undeclared name and a
	@# duplicate name are errors forever, and ALTER has zero uses in the
	@# corpus and is not going to be implemented. Twice now a fixture went
	@# stale because the next slice implemented the very thing it tested.
	@for t in bad-undeclared bad-verb bad-duplicate bad-ambiguous bad-vspace \
	         bad-valoccurs bad-occurs01 bad-addlit \
	         bad-mergein bad-merge1 bad-mergerel bad-mergekey bad-text-fraction \
	         bad-mergein bad-merge1 bad-mergerel bad-mergekey bad-mixfrac \
	         bad-seglimit bad-onident bad-transform bad-segalter bad-reserved bad-longlit bad-rptvsam bad-rptgen bad-fdclause bad-relextend bad-pqual; do \
	   if ./cobc370 $(T)/$$t.cbl -o /dev/null >/dev/null 2>&1; then \
	     echo "  $$t ACCEPTED -- it should have been rejected"; exit 1; \
	   else echo "  $$t rejected"; fi; \
	 done
	@echo "--- the return code is IKFCBL00's: the worst severity reported ---"
	@for t in "hello 0" "bad-rcwarn 4" "bad-rccaut 8" "bad-undeclared 12" \
	          "bad-rclimit 16" "bad-nosuchfile 16" "bad-segdecl 4"; do \
	   set -- $$t; ./cobc370 $(T)/$$1.cbl -I $(T) -o /dev/null >/dev/null 2>&1; rc=$$?; \
	   if [ $$rc -ne $$2 ]; then echo "  $$1: RC $$rc, expected $$2"; exit 1; \
	   else echo "  $$1: RC $$rc"; fi; \
	 done
	@echo "--- a warning or a caution still writes the assembler ---"
	@f=$$(mktemp); ./cobc370 $(T)/bad-rccaut.cbl -o $$f 2>/dev/null; \
	 grep -q "CL4'ABCDEFG'" $$f || { rm -f $$f; echo "  bad-rccaut: no assembler"; exit 1; }; \
	 rm -f $$f; echo "  bad-rccaut: written"
	@echo "--- every error is reported, not only the first ---"
	@n=$$(./cobc370 $(T)/bad-multi.cbl -o /dev/null 2>&1 | grep -c ':[0-9][0-9]*: '); \
	 if [ "$$n" -ne 3 ]; then echo "  bad-multi: expected 3 messages, got $$n"; \
	   ./cobc370 $(T)/bad-multi.cbl -o /dev/null; exit 1; \
	 else echo "  bad-multi: 3 messages, then a stop"; fi
	@n=$$(./cobc370 $(T)/bad-rptcol.cbl -o /dev/null 2>&1 | grep -c 'VIII 2\.\|column 132\|wants an integer'); \
	 if [ "$$n" -ne 7 ]; then echo "  bad-rptcol: expected 7 messages, got $$n"; \
	   ./cobc370 $(T)/bad-rptcol.cbl -o /dev/null; exit 1; \
	 else echo "  bad-rptcol: each of its 7 entries refused"; fi
	@echo "--- two-operand instructions keep both operands addressable ---"
	@f=$$(mktemp); trap 'rm -f "$$f"' EXIT; \
	 ./cobc370 $(T)/movebase.cbl -o "$$f" && \
	 awk '/MVC +0\(1,6\),D0000/ { valid = prev ~ /USING WSC0000,/ } \
	      { prev = $$0 } END { exit !valid }' "$$f" && \
	 ./cobc370 $(T)/condbase.cbl -o "$$f" && \
	 awk '/CLC +D0001\(8\),D0003/ { valid = prev ~ /USING WSC0000,/ } \
	      { prev = $$0 } END { exit !valid }' "$$f"
	@echo "--- shallow IFs can fill multiple condition blocks ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 128 129 4096 4097; do \
	   awk -v count=$$count -f $(T)/manyconds.awk > "$$d/manycond.cbl" && \
	   ./cobc370 "$$d/manycond.cbl" -o "$$d/manycond.asm" || exit 1; \
	 done
	@echo "--- shallow expressions can fill more than one node block ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 128 129 4096 4097 32768; do \
	   awk -v count=$$count -f $(T)/manynodes.awk > "$$d/manynode.cbl" && \
	   ./cobc370 "$$d/manynode.cbl" -o "$$d/manynode.asm" || exit 1; \
	 done; \
	 awk -v count=32769 -f $(T)/manynodes.awk > "$$d/manynode.cbl"; \
	 ./cobc370 "$$d/manynode.cbl" -o "$$d/manynode.asm" 2> "$$d/manynode.log"; \
	 rc=$$?; test $$rc -eq 16 && grep -q 'too many expression nodes' "$$d/manynode.log"
	@echo "--- -MMD names the copybooks a compile opened ---"
	@f=$$(mktemp); ./cobc370 $(T)/copytest.cbl -I $(T) -o /dev/null -MMD -MF $$f -MT copytest.asm; \
	 d=$$(cat $$f); rm -f $$f; \
	 for c in cpyws cpyrec cpyproc; do \
	   echo "$$d" | grep -qi "/$$c\.cpy" || { echo "  -MMD: $$c missing from:"; echo "$$d"; exit 1; }; \
	 done; echo "  -MMD: copytest.asm depends on its three copybooks"
	@echo "--- many CALL sites keep private parameter lists within reach ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 awk -v count=888 -f $(T)/manycalls.awk > "$$d/manycall.cbl" && \
	 ./cobc370 "$$d/manycall.cbl" -o "$$d/manycall.asm" && \
	 test "$$(grep -c '^CLX[0-9]* *DS' "$$d/manycall.asm")" -eq 890 && \
	 grep -q '12,CB' "$$d/manycall.asm" && \
	 grep -q '^CB[0-9]* *DC' "$$d/manycall.asm"
	@echo "--- paragraph ledgers span more than 1,024 labels ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 1024 1025 2982 4090; do \
	   awk -v count=$$count -f $(T)/manyparas.awk > "$$d/large.cbl" && \
	   ./cobc370 "$$d/large.cbl" -o "$$d/large.asm" && \
	   grep -Fqx "* P$$(printf '%04d' $$count)." "$$d/large.asm" && \
	   test "$$(grep -c '^CB[0-9]* *DC' "$$d/large.asm")" -eq 1 || exit 1; \
	 done
	@echo "--- constants pressure drops unused code block locators ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 awk -v count=800 -v pressure=1 -f $(T)/manyparas.awk > "$$d/conplace.cbl" && \
	 ./cobc370 "$$d/conplace.cbl" -o "$$d/conplace.asm" && \
	 grep -q '^CB0000 *DC' "$$d/conplace.asm" && \
	 grep -q '12,CB0000' "$$d/conplace.asm" && \
	 test "$$(grep -c '^CB[0-9]* *DC' "$$d/conplace.asm")" -eq 1
	@echo "--- large procedures keep nested PERFORM save cells and branch addresses near their code ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 cat $(T)/localcells.cbl > "$$d/cellctrl.cbl" && \
	 awk 'BEGIN { print "       UNUSED-PARAGRAPH."; \
	              for (i = 0; i < 2048; i++) print "           MOVE 0 TO CALL-COUNT."; \
	              print "           MOVE \"91\" TO CALL-COUNT."; \
	              print "           MOVE \"91\" TO CALL-COUNT." }' >> "$$d/cellctrl.cbl" && \
	 ./cobc370 "$$d/cellctrl.cbl" -o "$$d/cellctrl.asm" && \
	 grep -q 'local paragraph address' "$$d/cellctrl.asm" && \
	 grep -q 'local block locator' "$$d/cellctrl.asm" && \
	 grep -q 'skip the PERFORM site' "$$d/cellctrl.asm" && \
	 grep -q '^QV[0-9]* *DC *A(X[0-9]*)' "$$d/cellctrl.asm" && \
	 grep -q '^X[0-9]* *DC *A(F[0-9]*).*local exit' "$$d/cellctrl.asm" && \
	 test "$$(grep -c "^QT[0-9]* *DC *CL2'91'.*block.s literal" "$$d/cellctrl.asm")" -eq 1 && \
	 ! grep -q '^CB[0-9]* *DC' "$$d/cellctrl.asm"
	@echo "--- large procedures can use more than 8 KiB of padded literals ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 awk -f $(T)/bigtext.awk > "$$d/bigtext.cbl" && \
	 ./cobc370 "$$d/bigtext.cbl" -o "$$d/bigtext.asm" && \
	 grep -q "^QT[0-9]* *DC *CL40'ITEM-0239" "$$d/bigtext.asm"
	@echo "--- a sentence that all but fills a block is not pushed past it by its literals ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 awk -f $(T)/dense.awk > "$$d/dense.cbl" && \
	 ./cobc370 "$$d/dense.cbl" -o "$$d/dense.asm" && \
	 grep -q 'its block had no room' "$$d/dense.asm"
	@echo "--- distinct table strides use the bounded halfword constant pool ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 64 65 256; do \
	   awk -v count=$$count -f $(T)/halfwordpool.awk > "$$d/pool.cbl" && \
	   ./cobc370 "$$d/pool.cbl" -o "$$d/pool.asm" && \
	   test "$$(grep -c '^H[0-9]* *DC' "$$d/pool.asm")" -eq "$$count" || exit 1; \
	 done; \
	 awk -v count=257 -f $(T)/halfwordpool.awk > "$$d/pool.cbl" || exit 1; \
	 ./cobc370 "$$d/pool.cbl" -o "$$d/pool.asm" 2>"$$d/error"; rc=$$?; \
	 test $$rc -eq 16 && grep -q 'too many halfword constants' "$$d/error"
	@echo "--- the statement table: up to 24,576 with line numbers, 49,152 with -s ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 127 128 129 4097 24576 24577 49152 49153; do \
	   awk -v count=$$count -f $(T)/manystmts.awk > "$$d/m.cbl"; \
	   ./cobc370 "$$d/m.cbl" -o /dev/null 2> "$$d/e1"; r1=$$?; \
	   ./cobc370 "$$d/m.cbl" -s -o /dev/null 2> "$$d/e2"; r2=$$?; \
	   w1=0; w2=0; \
	   if [ $$count -gt 24576 ]; then w1=16; grep -q 'compile with -s\|too many statements' "$$d/e1" || exit 1; fi; \
	   if [ $$count -gt 49152 ]; then w2=16; grep -q 'too many statements' "$$d/e2" || exit 1; fi; \
	   [ $$r1 -eq $$w1 ] && [ $$r2 -eq $$w2 ] || { echo "  $$count statements: rc $$r1 and $$r2"; exit 1; }; \
	 done
	@echo "--- the data-item table: up to 16,384 ---"
	@d=$$(mktemp -d); trap 'rm -rf "$$d"' EXIT; \
	 for count in 124 125 1022 1023 16378; do \
	   awk -v count=$$count -f $(T)/manysyms.awk > "$$d/m.cbl" && \
	   ./cobc370 "$$d/m.cbl" -o "$$d/m.asm" && grep -q 'RETURN-CODE PIC' "$$d/m.asm" || exit 1; \
	 done; \
	 awk -v count=16379 -f $(T)/manysyms.awk > "$$d/m.cbl"; \
	 ./cobc370 "$$d/m.cbl" -o /dev/null 2> "$$d/e"; \
	 rc=$$?; test $$rc -eq 16 && grep -q 'too many data items' "$$d/e"
	@if command -v python3 >/dev/null 2>&1; then python3 -I ../bin/cobc-manual check; \
	 else echo "  manual: no python3 here, so its examples are not checked"; fi

# Every test program compiles, and to exactly the assembler committed beside
# it. Run on a case-sensitive filesystem (Linux CI) this is also what catches
# a COPY that only resolves because macOS ignores case (#46).
check-asm: cobc370
	@fail=0; n=0; tmp=$$(mktemp -d); \
	 for f in $(T)/*.cbl; do \
	   b=$$(basename $$f .cbl); case $$b in bad-*) continue;; esac; \
	   [ -f $(T)/$$b.asm ] || continue; n=$$((n+1)); \
	   ./cobc370 $$f -I $(T) -o $$tmp/$$b.asm 2>$$tmp/err; rc=$$?; \
	   if [ $$rc -ne 0 ] && [ $$rc -ne 4 ]; then \
	     echo "  $$b: does not compile: $$(head -1 $$tmp/err)"; fail=$$((fail+1)); \
	   elif ! cmp -s $$tmp/$$b.asm $(T)/$$b.asm; then \
	     echo "  $$b: assembler differs from the committed copy"; fail=$$((fail+1)); fi; \
	 done; rm -rf $$tmp; \
	 echo "check-asm: $$n programs, $$fail failing"; [ $$fail -eq 0 ]

# GnuCOBOL is not authoritative everywhere. DISPLAY of a signed DISPLAY item is
# one place it diverges: -std=mvs renders PIC S9(5) VALUE 12345 as "12345+",
# while ANS COBOL on the guest prints "1234E" -- the sign overpunched into the
# low-order digit, X'C5'. ANS only produces a separate trailing sign as an
# edited field, and that conversion is one-way. Where the two disagree the
# guest's own IKFCBL00 is the oracle; see tests/misc2.expected.
#
# The oracle. -std=mvs is not optional: GnuCOBOL's default dialect renders a
# decimal point for PIC 9(7)V99, which COBOL-74 does not -- V is implied, not
# stored. Comparing against the default dialect reads as a mismatch when the
# values are in fact identical.
COB_CONFIG_DIR ?= /usr/local/share/gnucobol/config
# tests/data/infile.txt must be an exact multiple of the record length with no
# newlines: ORGANIZATION SEQUENTIAL reads fixed-length records, so a trailing
# newline per line adds a byte each and manufactures a fifth, partial record.
oracle:
	@for t in arith compute grpperf iftest bigws occtest occmin edtest perftest rpttest; do \
	  COB_CONFIG_DIR=$(COB_CONFIG_DIR) cobc -x -std=mvs -o /tmp/oracle_$$t tests/$$t.cbl 2>/dev/null; \
	  /tmp/oracle_$$t > tests/$$t.expected; \
	  echo "--- $$t"; cat tests/$$t.expected; \
	done

# The MVS package, in ../out/mvs: COBC370.xmit (TSO TRANSMIT of the load
# library), COBC370.aws (the same library and COBCCLG on a standard-label
# tape, bin/cobc-mktape) and cobc370-mvs.zip with both, the documents and
# the manual's PDF (podman running, for the container that builds it).
# The clock is pinned, as370 and ld370 stamping it into the deck and the
# module, so two builds are the same bytes and the SHA256s reproduce; a
# release sets MVSDATE (YYDDD) and ASMDATE (MM/DD/YY) to its own day.
# cc370 1.6.6 with libc370 2.30.3 must be first on PATH: an as370 before
# 1.6.4 stops at 131,072 statements, which this compiler has passed.
MVSDATE ?= 26362
ASMDATE ?= 12/28/26
MVSCLOCK = ASMDATE=$(ASMDATE) ASMTIME=12.00 LDDATE=$(MVSDATE) LDTIME=120000
MVS = ../out/mvs
mvs: $(MVS)/cobc370-mvs.zip

$(MVS)/COBC370.xmit: cobc370.c picture.c picture_scan.c picture.h mvs370-millicode.c Makefile
	@mkdir -p $(MVS)
	cd .. && $(MVSCLOCK) cc370 -DMVS370 -O1 -std=gnu99 -I src \
	    src/cobc370.c src/picture.c src/picture_scan.c src/mvs370-millicode.c \
	    -Wl,--sparse-text -o out/mvs/COBC370 -flinker-output=xmit

$(MVS)/COBC370.aws: $(MVS)/COBC370.xmit ../jcl/COBCCLG.jcl ../bin/cobc-mktape
	LDDATE=$(MVSDATE) python3 ../bin/cobc-mktape $(MVS)/COBC370.xmit ../jcl/COBCCLG.jcl $@

# The manual rides in the zip: groups.io keeps one file per entry, so the
# zip is the whole package. The PDF names the commit it was built from and
# carries xelatex's own timestamp, so the zip is not the same bytes twice;
# the XMIT and the tape are. Build it after the CHANGES commit.
$(MVS)/cobc370-manual.pdf: ../docs/manual/*.md ../docs/manual/manual.yaml ../docs/manual/header.tex
	@mkdir -p $(MVS)
	cd .. && python3 -I bin/cobc-manual build pdf
	cp ../out/manual/cobc370.pdf $@

$(MVS)/cobc370-mvs.zip: $(MVS)/COBC370.xmit $(MVS)/COBC370.aws $(MVS)/cobc370-manual.pdf ../docs/INSTALL-MVS.txt ../CHANGES.md
	rm -rf $(MVS)/cobc370-mvs $@ && mkdir -p $(MVS)/cobc370-mvs
	cp $(MVS)/COBC370.xmit $(MVS)/COBC370.aws $(MVS)/cobc370-manual.pdf ../jcl/COBCCLG.jcl ../CHANGES.md $(MVS)/cobc370-mvs/
	cp ../docs/INSTALL-MVS.txt $(MVS)/cobc370-mvs/INSTALL.txt
	cd $(MVS)/cobc370-mvs && shasum -a 256 COBC370.xmit COBC370.aws > SHA256 \
	    && touch -t 20$$(echo $(ASMDATE) | awk -F/ '{print $$3$$1$$2}')1200 * . \
	    && cd .. && zip -qX -r cobc370-mvs.zip cobc370-mvs
	@cat $(MVS)/cobc370-mvs/SHA256

# The reference manual, docs/manual: out/manual/cobc370.html by pandoc, and
# cobc370.pdf by pandoc and xelatex in a container (bin/cobc-manual).
# manual-run runs its .run examples on MVS (TK5 up) and checks their print.
manual: cobc370
	python3 -I ../bin/cobc-manual build

manual-run: cobc370
	python3 -I ../bin/cobc-manual run

clean:
	rm -f cobc370 ../tests/*.asm

.PHONY: test check-asm oracle ragel clean mvs manual manual-run
