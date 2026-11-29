# AXI2TLUL Bridge formal example. Requires GNU Make and Q3AFORMAL on PATH,
# or pass Q3A=<installed executable path>. Result directories are never cleaned.

Q3A ?= q3aformal-sourcecheck.exe
PROJECT ?= axi2tlul.q3a
EVENT_PROJECT ?= axi2tlul-eventmask.q3a
INVARIANT ?=
PROPERTY ?=
FRAMES ?= 32
MAX_DEPTH ?= 128
K ?= 4
CASE ?= results/runs/run-$(shell date +%Y%m%d-%H%M%S)
BUNDLE = $(CASE)/bundle
EVIDENCE = $(CASE)/evidence
WAVEFORMS = $(CASE)/waveforms
VCD ?= $(WAVEFORMS)/counterexample.vcd
BUG_ID ?=
BUG_TITLE ?=
BUG_CASE = results/bugs/$(BUG_ID)-$(BUG_TITLE)

.PHONY: help check-tool check-inputs properties preprocess prove-pdr induction verify-pdr \
        verify-bundle gui gui-empty debug-html bmc bug-case vcd-html \
        event-prove event-verify-proof event-check event-replay event-gui

help:
	@echo "AXI2TLUL Bridge Q3AFORMAL example"
	@echo "  make check-tool [Q3A=path]"
	@echo "  make check-inputs"
	@echo "  make properties PROJECT=axi2tlul.q3a"
	@echo "  make preprocess PROJECT=axi2tlul.q3a"
	@echo "  make prove-pdr PROJECT=... PROPERTY=... CASE=results/runs/run-001"
	@echo "  make induction PROJECT=... PROPERTY=... K=4 CASE=results/runs/induction-001"
	@echo "  make verify-pdr PROJECT=... PROPERTY=... CASE=results/runs/run-001"
	@echo "  make verify-bundle CASE=results/runs/run-001"
	@echo "  make gui CASE=results/runs/run-001 | make gui-empty"
	@echo "  make debug-html CASE=results/runs/run-001"
	@echo "  make bmc PROJECT=... PROPERTY=... FRAMES=32 CASE=results/runs/bmc-001"
	@echo "  make vcd-html VCD=... CASE=results/runs/run-001"
	@echo "  make bug-case BUG_ID=BUG-001 BUG_TITLE=short-title"
	@echo "  make event-prove EVENT_PROJECT=... PROPERTY=... CASE=... [INVARIANT=...]"
	@echo "  make event-verify-proof EVENT_PROJECT=... PROPERTY=... CASE=... [INVARIANT=...]"
	@echo "  make event-check EVENT_PROJECT=... PROPERTY=... FRAMES=32 CASE=..."
	@echo "  make event-replay EVENT_PROJECT=... PROPERTY=... CASE=..."
	@echo "  make event-gui EVENT_PROJECT=... PROPERTY=... CASE=..."
	@echo "No clean target is provided; retain all evidence and use a new CASE."

check-tool:
	@"$(Q3A)" --version

check-inputs:
	@test -f design/AXI2TLUL_Bridge_Design_Specification.md || { echo "Missing copied design specification"; exit 2; }
	@test -d design/rtl || { echo "Missing design/rtl input directory"; exit 2; }
	@find design/rtl -type f \( -iname '*.sv' -o -iname '*.v' -o -iname '*.vh' -o -iname '*.svh' \) -print -quit | grep -q . || { echo "RTL has not been supplied under design/rtl"; exit 2; }
	@echo "Specification and RTL source files are present. Project manifest is checked separately."

properties:
	@"$(Q3A)" properties "$(PROJECT)"

preprocess:
	@"$(Q3A)" --preprocess-project "$(PROJECT)"

prove-pdr:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)" || { echo "CASE already exists; choose a new path to preserve prior evidence: $(CASE)"; exit 2; }
	@mkdir -p "$(EVIDENCE)" "$(WAVEFORMS)"
	@"$(Q3A)" prove "$(PROJECT)" --engine pdr --property "$(PROPERTY)" --max-depth "$(MAX_DEPTH)" --evidence-dir "$(EVIDENCE)" --bundle-dir "$(BUNDLE)" > "$(CASE)/prove.json" 2> "$(CASE)/prove.stderr.log"

induction:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)" || { echo "CASE already exists; choose a new path to preserve prior evidence: $(CASE)"; exit 2; }
	@mkdir -p "$(EVIDENCE)" "$(WAVEFORMS)"
	@"$(Q3A)" prove "$(PROJECT)" --engine induction --property "$(PROPERTY)" --k "$(K)" --output-prefix "$(EVIDENCE)/induction" --bundle-dir "$(BUNDLE)" > "$(CASE)/prove.json" 2> "$(CASE)/prove.stderr.log"

verify-pdr:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)/verify-pdr.log" || { echo "Verification log already exists; preserve it and use a new CASE."; exit 2; }
	@"$(Q3A)" verify-pdr "$(PROJECT)" --property "$(PROPERTY)" --evidence-dir "$(EVIDENCE)" > "$(CASE)/verify-pdr.log" 2>&1

verify-bundle:
	@test ! -e "$(CASE)/verify-bundle.log" || { echo "Verification log already exists; preserve it and use a new CASE."; exit 2; }
	@"$(Q3A)" --verify-bundle "$(BUNDLE)" --require-source-model > "$(CASE)/verify-bundle.log" 2>&1

gui:
	@"$(Q3A)" gui "$(BUNDLE)"

gui-empty:
	@"$(Q3A)" gui

debug-html:
	@test ! -e "$(WAVEFORMS)/debug.html" || { echo "Debug HTML already exists; preserve it and use a new CASE."; exit 2; }
	@"$(Q3A)" debug "$(BUNDLE)" > "$(WAVEFORMS)/debug.html"

bmc:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)" || { echo "CASE already exists; choose a new path to preserve prior evidence: $(CASE)"; exit 2; }
	@mkdir -p "$(WAVEFORMS)"
	@"$(Q3A)" prove "$(PROJECT)" --engine bmc --property "$(PROPERTY)" --frames "$(FRAMES)" --vcd "$(VCD)" --html "$(WAVEFORMS)/counterexample.html" --bundle-dir "$(BUNDLE)" > "$(CASE)/prove.json" 2> "$(CASE)/prove.stderr.log"

bug-case:
	@test -n "$(BUG_ID)" || { echo "Set BUG_ID, for example BUG-001"; exit 2; }
	@test -n "$(BUG_TITLE)" || { echo "Set BUG_TITLE as a short path-safe title"; exit 2; }
	@test ! -e "$(BUG_CASE)" || { echo "Bug folder already exists; use a new ID/title and preserve earlier evidence."; exit 2; }
	@mkdir -p "$(BUG_CASE)/waveforms"
	@echo "Created retained bug evidence folder: $(BUG_CASE)"

vcd-html:
	@test -f "$(VCD)" || { echo "VCD file not found: $(VCD)"; exit 2; }
	@mkdir -p "$(WAVEFORMS)"
	@test ! -e "$(WAVEFORMS)/waveform.html" || { echo "Waveform HTML already exists; preserve it and use a new CASE."; exit 2; }
	@"$(Q3A)" trace view-vcd "$(VCD)" > "$(WAVEFORMS)/waveform.html"

event-prove:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)" || { echo "CASE already exists; choose a new path: $(CASE)"; exit 2; }
	@mkdir -p "$(CASE)"
	@"$(Q3A)" dev-prove-events "$(EVENT_PROJECT)" --property "$(PROPERTY)" --output-dir "$(EVIDENCE)" $(if $(INVARIANT),--invariant-signal "$(INVARIANT)") > "$(CASE)/prove.json" 2> "$(CASE)/prove.stderr.log"

event-verify-proof:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)/verify-proof.json" || { echo "Verification log already exists."; exit 2; }
	@"$(Q3A)" dev-verify-event-proof "$(EVENT_PROJECT)" --property "$(PROPERTY)" --evidence-dir "$(EVIDENCE)" $(if $(INVARIANT),--invariant-signal "$(INVARIANT)") > "$(CASE)/verify-proof.json" 2> "$(CASE)/verify-proof.stderr.log"

event-check:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)" || { echo "CASE already exists; choose a new path: $(CASE)"; exit 2; }
	@mkdir -p "$(CASE)"
	@"$(Q3A)" dev-check-events "$(EVENT_PROJECT)" --property "$(PROPERTY)" --output-dir "$(WAVEFORMS)" --frames "$(FRAMES)" > "$(CASE)/check.json" 2> "$(CASE)/check.stderr.log"

event-replay:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@test ! -e "$(CASE)/replay.json" || { echo "Replay log already exists."; exit 2; }
	@"$(Q3A)" dev-verify-events "$(EVENT_PROJECT)" --property "$(PROPERTY)" --evidence-dir "$(WAVEFORMS)" > "$(CASE)/replay.json" 2> "$(CASE)/replay.stderr.log"

event-gui:
	@test -n "$(PROPERTY)" || { echo "Set PROPERTY=<property_name>"; exit 2; }
	@"$(Q3A)" dev-gui-events "$(EVENT_PROJECT)" --property "$(PROPERTY)" --evidence-dir "$(WAVEFORMS)"
