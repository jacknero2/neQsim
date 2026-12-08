// Tests for dense matrix algebra, the Hermitian eigen-solver, and the
// formatting helpers.
//
// Build and run:  make tests/matrix && ./build/debug/bin/tests/matrix
// All test programs:  make test

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

#include "simulator_backend/common.h"
#include "simulator_backend/gates.h"
#include "simulator_backend/matrix.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using testing::TestContext;
using testing::RandomMatrix;

void TestMatrixAlgebra(TestContext& test) {
  const Matrix pauli_x = Gate::PauliX().matrix();
  const Matrix pauli_y = Gate::PauliY().matrix();
  const Matrix pauli_z = Gate::PauliZ().matrix();
  const Complex i(0.0, 1.0);

  test.Expect((pauli_x * pauli_y).IsApproximatelyEqual(i * pauli_z),
              "XY = iZ");
  test.Expect((pauli_x * pauli_x).IsIdentity(), "X^2 = I");
  test.Expect(pauli_y.Adjoint().IsApproximatelyEqual(pauli_y),
              "Y is self-adjoint");
  test.ExpectNear(Matrix::Identity(8).Trace().real(), 8.0, 1e-12,
                  "Tr(I_8) = 8");

  const Matrix x_tensor_z = pauli_x.Tensor(pauli_z);
  test.Expect(x_tensor_z.rows() == 4 && x_tensor_z.columns() == 4,
              "X ⊗ Z is 4x4");
  test.ExpectNear(x_tensor_z(0, 2).real(), 1.0, 1e-12, "(X⊗Z)[0][2] = 1");
  test.ExpectNear(x_tensor_z(1, 3).real(), -1.0, 1e-12,
                  "(X⊗Z)[1][3] = -1");

  test.Expect(Gate::Hadamard().matrix().IsUnitary(), "H is unitary");
  test.Expect(!Matrix(2, 2, {1, 1, 0, 1}).IsUnitary(),
              "Shear matrix is not unitary");
  test.Expect(pauli_z.IsDiagonal() && !pauli_x.IsDiagonal(),
              "Diagonal detection");
}

void TestHermitianEigenDecomposition(TestContext& test) {
  std::mt19937_64 generator(1);
  constexpr std::size_t kDimensions[] = {2, 3, 4, 8, 16};
  for (std::size_t dimension : kDimensions) {
    const Matrix random = RandomMatrix(dimension, generator);
    const Matrix hermitian = random + random.Adjoint();
    const EigenDecomposition decomposition = DiagonalizeHermitian(hermitian);

    std::vector<Complex> eigenvalues(decomposition.eigenvalues.begin(),
                                     decomposition.eigenvalues.end());
    const Matrix residual =
        hermitian * decomposition.eigenvectors -
        decomposition.eigenvectors * Matrix::Diagonal(eigenvalues);
    double worst = 0.0;
    for (const Complex& entry : residual.entries()) {
      worst = std::max(worst, std::abs(entry));
    }
    const std::string size = std::to_string(dimension);
    test.Expect(worst < 1e-10, "A V = V Λ for " + size + "x" + size);
    test.Expect(decomposition.eigenvectors.IsUnitary(1e-10),
                "Eigenvectors unitary for " + size + "x" + size);
    test.Expect(std::is_sorted(decomposition.eigenvalues.begin(),
                               decomposition.eigenvalues.end()),
                "Eigenvalues ascending for " + size + "x" + size);
  }
}

void TestFormatting(TestContext& test) {
  test.Expect(FormatComplex(Complex(0.5, -0.5)) == "0.5-0.5i",
              "FormatComplex mixed");
  test.Expect(FormatComplex(Complex(0.0, 1.0)) == "i", "FormatComplex i");
  test.Expect(FormatComplex(Complex(0.0, -2.0)) == "-2i",
              "FormatComplex -2i");
  test.Expect(FormatComplex(Complex(1e-12, 0.0)) == "0",
              "FormatComplex tiny is 0");
  test.Expect(FormatKet(5, 3) == "|101>", "FormatKet(5, 3)");
  test.Expect(FormatAngle(kPi / 2) == "π/2", "FormatAngle π/2");
  test.Expect(FormatAngle(-3 * kPi / 4) == "-3π/4", "FormatAngle -3π/4");
  test.Expect(FormatAngle(0.3) == "0.3", "FormatAngle 0.3");
}

constexpr testing::TestCase kTestCases[] = {
    {"Matrix algebra", TestMatrixAlgebra},
    {"Hermitian eigen-decomposition", TestHermitianEigenDecomposition},
    {"Formatting", TestFormatting},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Matrix", quantum::kTestCases);
}
