all: chip2v sim 

chip2v: tools/chip2v.c
	clang -std=c90 -Wall -Wextra -Werror -pedantic -o chip2v tools/chip2v.c

sim: chip2v rtl/ternary.chip 
	mkdir -p build/
	./chip2v -o build/ternary.v rtl/ternary.chip
	../oss-cad-suite/bin/iverilog -o build/sim build/ternary.v

gm: bt12
	../oss-cad-suite/bin/yosys -ql synth.log -p 'read_verilog -defer -sv cpu.v ram.v lib_tern.v ter.v; synth_gatemate -top bttop -luttree -nomx8 -json bttop.json ; write_verilog -norename -noattr bttop_ys.v'
	../oss-cad-suite/bin/nextpnr-himbaechel --device CCGM1A1 --json bttop.json ${config:PRFLAGS} --vopt out=bttop.txt --router router2 --freq 10 --write bttop_pr.json

clean:
	rm -f chip2v 
	rm -rf build/
