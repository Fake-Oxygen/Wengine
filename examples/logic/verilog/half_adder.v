// half_adder.v: gate primitives only (ANSI ports).
//
// xor computes sum, and computes carry. Each primary input feeds two
// gate pins, so the importer ties them: the block interface has 2
// inputs (a, b) and 2 outputs (XOR1.Y = sum, AND1.Y = carry), not 4.
//
// Run:
//   printf 'logic import-verilog examples/logic/verilog/half_adder.v\nlogic solve --in 11\nexit\n' | ./build/PhysicsSimApp
// Expect: `imported 2 gates 0 wires`; solve echoes `in: 11 ...` and
// prints XOR1.Y=0 and AND1.Y=1 (01 gives XOR1.Y=1, AND1.Y=0).
module half_adder (input wire a, input wire b, output wire sum, output wire carry);
  xor u_sum (sum, a, b);
  and u_carry (carry, a, b);
endmodule
