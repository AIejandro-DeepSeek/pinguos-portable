run
print $_siginfo._sifields._sigfault.si_addr
print s_disp
print *s_disp
info registers x0 x1 x2 x3
info symbol $pc
x/6i $pc-20
bt
quit
