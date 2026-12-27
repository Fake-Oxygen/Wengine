#include "wengine/solvers/ohm_law.hpp"

#include <glm/vec3.hpp>

int main() {
  using namespace wengine::units::literals;
  const auto solution = wengine::solvers::OhmLawSolver::solve_from_ui(12.0_V, 3.0_A);
  const glm::dvec3 reading{12.0, solution.resistance.get(), solution.power.get()};
  return reading == glm::dvec3{12.0, 4.0, 36.0} ? 0 : 1;
}
