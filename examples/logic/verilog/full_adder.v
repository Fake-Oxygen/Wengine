// full_adder.v: assign expressions over an internal wire (ANSI ports).
//
// t = a ^ b is computed once through wire t and fanned out to two
// consumers; sum = t ^ cin and carry = (a & b) | (cin & t). Operators
// plus per-assign BUFs give 8 gates. Block inputs in derived order
// are a, b, cin; block outputs are BUF2.Y (sum) and BUF3.Y (carry).
//
// Run:
//   printf 'logic import-verilog examples/logic/verilog/full_adder.v\nlogic solve --in 111\nexit\n' | ./build/PhysicsSimApp
// Expect: `imported 8 gates 7 wires`; solve --in 111 prints
// BUF2.Y=1 and BUF3.Y=1 (110 gives BUF2.Y=0, BUF3.Y=1).
module full_adder (input wire a, input wire b, input wire cin, output wire sum, output wire carry);
  wire t;
  assign t = a ^ b;
  assign sum = t ^ cin;
  assign carry = (a & b) | (cin & t);
endmodule
