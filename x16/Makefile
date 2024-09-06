BUILD = build
AS = 64tass
ASFLAGS =  --vice-labels -Wall
P8 = prog8c
P8FLAGS = -target cx16 -out $(BUILD) -asmlist
TERM_SRC = prg/term/term.asm net/api.asm
CFG_SRC = prg/cfg/cfg.asm prg/cfg/ansi.asm net/api.asm
NET_SRC = common/spi.asm net/api.asm net/net.asm

all: $(BUILD)/net.bin $(BUILD)/cfg.prg $(BUILD)/term.prg

$(BUILD):
	@mkdir build

$(BUILD)/net.bin: $(BUILD) $(NET_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -b -l $(BUILD)/net.sym -L $(BUILD)/net.list -o $@ $(NET_SRC)

$(BUILD)/term.prg: $(BUILD) $(TERM_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -l $(BUILD)/term.sym -L $(BUILD)/term.list -o $@ $(TERM_SRC)

$(BUILD)/cfg.prg: $(BUILD) $(CFG_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -l $(BUILD)/cfg.sym -L $(BUILD)/cfg.list -o $@ $(CFG_SRC)

run_term: $(BUILD)/term.prg
	curl -X POST --data-binary @$(BUILD)/term.prg http://calypso.local:8080/run.prg

run_cfg: $(BUILD)/cfg.prg
	curl -X POST --data-binary @$(BUILD)/cfg.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
