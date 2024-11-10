BUILD = build
AS = 64tass
ASFLAGS = --mw65c02 --vice-labels -Wall -a
TXRX232_SRC = txrx232.asm ../../net/api.asm

all: $(BUILD)/txrx232.prg

$(BUILD):
	@mkdir build

$(BUILD)/txrx232.prg: $(BUILD) $(TXRX232_SRC)
	$(AS) $(ASFLAGS) -l $(BUILD)/txrx232.sym -L $(BUILD)/txrx232.list -o $@ $(TXRX232_SRC)

run: $(BUILD)/txrx232.prg
	caly r $(BUILD)/txrx232.prg

clean:
	rm -rf $(BUILD)
