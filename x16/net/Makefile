BUILD = build
AS = 64tass
ASFLAGS =  --vice-labels -Wall
P8 = prog8c
P8FLAGS = -target cx16 -out $(BUILD) -asmlist
PING_SRC = ping.p8
TCPTEST_SRC = tcptest.asm api.asm
TERM_SRC = term.asm api.asm ansi.asm
NET_SRC = ../common/spi.asm api.asm net.asm

all: $(BUILD)/net.bin $(BUILD)/term.prg $(BUILD)/tcptest.prg $(BUILD)/ping.prg

$(BUILD):
	@mkdir build

$(BUILD)/ping.prg: $(BUILD) $(PING_SRC) net.asm net.p8
	$(P8) $(P8FLAGS) $(PING_SRC)

$(BUILD)/tcptest.prg: $(BUILD) $(TCPTEST_SRC)
	$(AS) --m65816 $(ASFLAGS) -l $(BUILD)/tcptest.sym -L $(BUILD)/tcptest.list -o $@ $(TCPTEST_SRC)

$(BUILD)/term.prg: $(BUILD) $(TERM_SRC)
	$(AS) --m65816 $(ASFLAGS) -Dcfg=0 -l $(BUILD)/term.sym -L $(BUILD)/term.list -o $@ $(TERM_SRC)

$(BUILD)/net.bin: $(BUILD) $(NET_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -b -l $(BUILD)/net.sym -L $(BUILD)/net.list -o $@ $(NET_SRC)

$(BUILD)/cfg.prg: $(BUILD) $(TERM_SRC)
	$(AS) --mw65c02 $(ASFLAGS) -Dcfg=1 -l $(BUILD)/cfg.sym -L $(BUILD)/cfg.list -o $@ $(TERM_SRC)

update_net: $(BUILD)/net.bin
	curl -X PUT --data-binary @$(BUILD)/net.bin http://calypso.local/NET.BIN

run_ping: $(BUILD)/ping.prg update_net
	curl -X POST --data-binary @$(BUILD)/ping.prg http://calypso.local:8080/run.prg

run_tcptest: $(BUILD)/tcptest.prg update_net
	curl -X POST --data-binary @$(BUILD)/tcptest.prg http://calypso.local:8080/run.prg

run_term: $(BUILD)/term.prg update_net
	curl -X POST --data-binary @$(BUILD)/term.prg http://calypso.local:8080/run.prg

run_cfg: $(BUILD)/cfg.prg update_net
	curl -X POST --data-binary @$(BUILD)/cfg.prg http://calypso.local:8080/run.prg

clean:
	rm -rf $(BUILD)
