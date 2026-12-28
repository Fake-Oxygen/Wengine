module half_adder (input wire a, input wire b, output wire sum, output wire carry);
  xor u_sum (sum, a, b);
  and u_carry (carry, a, b);
endmodule
