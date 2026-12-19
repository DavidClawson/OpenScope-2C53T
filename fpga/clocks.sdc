# What each clock really runs at, with 10% to spare (20% on the fast recorder).
create_clock -period 36.0 [get_ports osc]
create_clock -period 15.1 [get_ports sclk]
create_clock -period 6.6 [get_pins u_pll/CLKOUTD]
create_clock -period 14.5 [get_pins u_pll/CLKOUTD3]
