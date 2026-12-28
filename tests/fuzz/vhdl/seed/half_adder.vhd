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
