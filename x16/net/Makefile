BUILD = build
AS = 64tass
ASFLAGS = --m65816 --vice-labels -Wall
P8 = prog8c
P8FLAGS = -target cx16 -out $(BUILD) -asmlist
PING_SRC = ping.p8
TCPTEST_SRC = tcptest.asm ../common/spi.asm api.asm net.asm
TERM_SRC = term.asm ../common/spi.asm api.asm net.asm

all: $(BUILD)/ping.prg $(BUILD)/tcptest.prg $(BUILD)/term.prg

$(BUILD):
	@mkdir build

$(BUILD)/ping.prg: $(BUILD) $(PING_SRC) net.asm
	$(P8) $(P8FLAGS) $(PING_SRC)

$(BUILD)/tcptest.prg: $(BUILD) $(TCPTEST_SRC)
	$(AS) $(ASFLAGS) -l $(BUILD)/tcptest.sym -L $(BUILD)/tcptest.list -o $@ $(TCPTEST_SRC)

$(BUILD)/term.prg: $(BUILD) $(TERM_SRC)
	$(AS) $(ASFLAGS) -l $(BUILD)/term.sym -L $(BUILD)/term.list -o $@ $(TERM_SRC)

run_ping: $(BUILD)/ping.prg
	curl -X POST --data-binary @$(BUILD)/ping.prg http://calypso.local:8080/run.prg

run_tcptest: $(BUILD)/tcptest.prg
	curl -X POST --data-binary @$(BUILD)/tcptest.prg http://calypso.local:8080/run.prg

run_term: $(BUILD)/term.prg
	curl -X POST --data-binary @$(BUILD)/term.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
