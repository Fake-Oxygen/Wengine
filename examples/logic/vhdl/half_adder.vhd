-- half_adder.vhd: structural port maps only (primitive gate components).
--
-- xor_gate computes sum, and_gate computes carry. Each primary input
-- feeds two gate pins, so the importer ties them: the block interface
-- has 2 inputs (a, b) and 2 outputs (XOR1.Y = sum, AND1.Y = carry),
-- not 4. Named associations may appear in any order (u_carry lists
-- its output first); gate input order follows the component
-- declaration, so u_carry still wires pin 1 <- a, pin 2 <- b.
--
-- Run:
--   printf 'logic import-vhdl examples/logic/vhdl/half_adder.vhd\nlogic solve --in 11\nexit\n' | ./build/PhysicsSimApp
-- Expect: `imported 2 gates 0 wires`; solve echoes `in: 11 ...` and
-- prints XOR1.Y=0 and AND1.Y=1 (01 gives XOR1.Y=1, AND1.Y=0).
library ieee;
use ieee.std_logic_1164.all;

entity half_adder is
  port (
    a : in std_logic;
    b : in std_logic;
    sum : out std_logic;
    carry : out std_logic
  );
end entity half_adder;

architecture structural of half_adder is
  component xor_gate is
    port (a : in std_logic; b : in std_logic; y : out std_logic);
  end component xor_gate;
  component and_gate is
    port (a : in std_logic; b : in std_logic; y : out std_logic);
  end component and_gate;
begin
  u_sum : xor_gate port map (a => a, b => b, y => sum);
  u_carry : and_gate port map (y => carry, a => a, b => b);
end architecture structural;
