BUILD = build
AS = 64tass
ASFLAGS = --mw65c02 --vice-labels -Wall
DRVINST_SRC = driver/drvinst.asm common/spi.asm
CFG_SRC = cfg/cfg.asm cfg/ansi.asm net/api.asm
NET_SRC = common/spi.asm net/api.asm net/net.asm

all: $(BUILD)/net.bin $(BUILD)/net_emu.bin $(BUILD)/cfg.prg $(BUILD)/drvinst.prg

$(BUILD):
	@mkdir build

$(BUILD)/net.bin: $(BUILD) $(NET_SRC)
	$(AS) $(ASFLAGS) -Demu=0 -b -l $(BUILD)/net.sym -L $(BUILD)/net.list -o $@ $(NET_SRC)

$(BUILD)/net_emu.bin: $(BUILD) $(NET_SRC)
	$(AS) $(ASFLAGS) -Demu=1 -b -o $@ $(NET_SRC)

$(BUILD)/cfg.prg: $(BUILD) $(CFG_SRC)
	$(AS) $(ASFLAGS) -l $(BUILD)/cfg.sym -L $(BUILD)/cfg.list -o $@ $(CFG_SRC)

# two passes: drvsum.py sums the driver image of the first, the second embeds it
$(BUILD)/drvinst.prg: $(BUILD) $(DRVINST_SRC) driver/driver.asm driver/i2c.asm drvsum.py
	$(AS) $(ASFLAGS) -D DRVSUM=0 -o $@ $(DRVINST_SRC)
	$(AS) $(ASFLAGS) -D DRVSUM=$$(python3 drvsum.py $@) -l $(BUILD)/drvinst.sym -L $(BUILD)/drvinst.list -o $@ $(DRVINST_SRC)

run_cfg: $(BUILD)/cfg.prg
	curl -X POST --data-binary @$(BUILD)/cfg.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
