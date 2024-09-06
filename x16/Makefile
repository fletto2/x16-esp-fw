BUILD = build
AS = 64tass
ASFLAGS =  --vice-labels -Wall
CFG_SRC = cfg/cfg.asm cfg/ansi.asm net/api.asm
NET_SRC = common/spi.asm net/api.asm net/net.asm

all: $(BUILD)/net.bin $(BUILD)/cfg.prg

$(BUILD):
	@mkdir build

$(BUILD)/net.bin: $(BUILD) $(NET_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -b -l $(BUILD)/net.sym -L $(BUILD)/net.list -o $@ $(NET_SRC)

$(BUILD)/cfg.prg: $(BUILD) $(CFG_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -l $(BUILD)/cfg.sym -L $(BUILD)/cfg.list -o $@ $(CFG_SRC)

run_cfg: $(BUILD)/cfg.prg
	curl -X POST --data-binary @$(BUILD)/cfg.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
