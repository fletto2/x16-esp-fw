BUILD = build
P8 = prog8c
P8FLAGS = -target cx16 -out $(BUILD) -asmlist
SRC = ping.p8

all: $(BUILD)/ping.prg

$(BUILD):
	@mkdir build

$(BUILD)/ping.prg: $(BUILD) $(SRC) net.asm
	$(P8) $(P8FLAGS) $(SRC)

run_ping: $(BUILD)/ping.prg
	curl -X POST --data-binary @$(BUILD)/ping.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
