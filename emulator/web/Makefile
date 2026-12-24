# The OpenScope web simulator. See README.md.
#   make         the browser version, into build/site/ (needs Emscripten)
#   make native  the same code as a PC program that writes screenshots
#   make test    native, then check every demo screen
#   make serve   build and serve on http://localhost:8253
FW    = ../../firmware
SRC   = $(FW)/src
B     = build

# Everything that draws, measures or handles keys is the firmware's own file.
# Hardware drivers are replaced by sim_hw.c; list a new UI source here if the
# link says it is missing.
FW_C  = $(filter-out %/charge_screen.c,$(wildcard $(SRC)/ui/*.c)) \
        $(filter-out %/font.c,$(wildcard $(SRC)/fonts/*.c)) $(wildcard $(SRC)/dsp/*.c) $(wildcard $(SRC)/tasks/*.c) \
        $(SRC)/util/auto_off.c $(SRC)/modules/alternator_test.c \
        $(addprefix $(SRC)/drivers/,meter_data.c meter_auto.c meter_autoselect.c fpga_meter_plan.c)
SIM_C = sim_main.c sim_rtos.c sim_lcd.c sim_text.c sim_hw.c

# The release image's flags (guest-coldtrace in firmware/Makefile), plus
# FPGA_METER_SUBMODES so every meter function can be looked at.
DEFS  = -DFEATURE_FFT -DGUEST_BUILD -DFPGA_WARM_HANDOFF_TEST=1 -DFPGA_USART_SILENT_SCOPE=1 \
        -DFPGA_CONFIG_B=1 -DFPGA_CONFIG_B_ARM=1 -DFPGA_METER_SUBMODES=1
INC   = -Ishim -I. -I$(B) -I$(FW)/include -I$(SRC) \
        $(addprefix -I$(SRC)/,ui drivers dsp tasks util decode modules fonts)
CF    = -std=gnu11 -O2 -Wall -Wno-unused -include sim_text.h $(DEFS) $(INC)
LIBS  = -lm

WEB_O    = $(addprefix $(B)/web/,$(notdir $(FW_C:.c=.o) $(SIM_C:.c=.o)))
NATIVE_O = $(addprefix $(B)/native/,$(notdir $(FW_C:.c=.o) $(SIM_C:.c=.o) shots.o))
vpath %.c $(sort $(dir $(FW_C)))

LANGS = $(wildcard ../../translations/*.json)
all: $(addprefix $(B)/site/,sim.js index.html lang.js screens.json texts.json version.txt) \
     $(LANGS:../../translations/%=$(B)/site/lang/%)

$(B)/main_ui.c: $(SRC)/main.c Makefile | $(B)/web $(B)/native
	@grep -q '^int main(void)$$' $< || { echo "main() not found in $<"; exit 1; }
	sed '/^int main(void)$$/,$$d' $< > $@

$(B)/web/%.o: %.c $(B)/main_ui.c Makefile
	emcc -c $(CF) -MMD $< -o $@
$(B)/native/%.o: %.c $(B)/main_ui.c Makefile
	$(CC) -c $(CF) -g -MMD $< -o $@

$(B)/site/sim.js: $(WEB_O) | $(B)/site
	emcc -O2 $(WEB_O) $(LIBS) -o $@ -sASYNCIFY -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=web,worker,node \
	  -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=262144 -sEXPORTED_RUNTIME_METHODS=HEAPU8
$(B)/site/%: % | $(B)/site
	cp $< $@
$(B)/site/lang/%: ../../translations/% | $(B)/site
	cp $< $@
$(B)/site/texts.json: $(B)/shots find_texts.py | $(B)/site
	python3 find_texts.py $@
$(B)/site/version.txt: FORCE | $(B)/site
	git describe --always --dirty --exclude='*' > $@
FORCE:

native: $(B)/shots
$(B)/shots: $(NATIVE_O)
	$(CC) $(NATIVE_O) $(LIBS) -o $@

test: native
	python3 test_sim.py
	@if [ -f $(B)/site/sim.js ]; then node check_translations.mjs; \
	else echo "translations NOT CHECKED: no browser build"; fi
serve: all
	python3 -m http.server -b 127.0.0.1 -d $(B)/site 8253

$(B)/web $(B)/native $(B)/site:
	mkdir -p $@ $(B)/site/lang
clean:
	rm -rf $(B)
.PHONY: all native test serve clean FORCE
-include $(WEB_O:.o=.d) $(NATIVE_O:.o=.d)
