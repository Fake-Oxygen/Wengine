// mux_assign.v: assign expressions only (non-ANSI ports).
//
// y = (a & sel) | (b & ~sel): the 2:1 mux. Each operator becomes one
// gate and each assign lands through one BUF, so 8 gates total
// (NOT/BUF, AND/BUF, AND/BUF, OR/BUF). Block inputs in derived order
// are sel, a, b (sel feeds two pins and is tied to one block input);
// the single block output is BUF4.Y (delivered under its gate name).
//
// Run:
//   printf 'logic import-verilog examples/logic/verilog/mux_assign.v\nlogic solve --in 101\nexit\n' | ./build/PhysicsSimApp
// Expect: `imported 8 gates 7 wires`; solve --in 101 (sel=1, a=0,
// b=1) picks a, so BUF4.Y=0. --in 001 (sel=0, a=0, b=1) gives 1.
module mux2 (sel, a, b, y);
  input sel;
  input a;
  input b;
  output y;
  wire nsel, t1, t2;
  assign nsel = ~sel;
  assign t1 = a & sel;
  assign t2 = b & nsel;
  assign y = t1 | t2;
endmodule
