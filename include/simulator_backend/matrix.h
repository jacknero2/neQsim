// Small dense complex matrix used for gates, observables, and the fused
// operators produced by the Converter. Matrices here are tiny (2^k x 2^k for
// a k-qubit gate); the full register is never materialized as a matrix.

#ifndef NEQSIM_SIMULATOR_BACKEND_MATRIX_H_
#define NEQSIM_SIMULATOR_BACKEND_MATRIX_H_

#include <cstddef>
#include <initializer_list>
#include <string>
#include <vector>

#include "simulator_backend/common.h"

namespace quantum {

class Matrix {
 public:
  // Empty 0 x 0 matrix.
  Matrix() = default;

  // rows x columns matrix filled with zeros.
  Matrix(std::size_t rows, std::size_t columns);

  // rows x columns matrix from entries listed in row-major order, e.g.
  // Matrix(2, 2, {0, 1, 1, 0}) is Pauli X.
  Matrix(std::size_t rows, std::size_t columns,
         std::initializer_list<Complex> entries);

  // dimension x dimension identity matrix.
  static Matrix Identity(std::size_t dimension);

  // Diagonal matrix with `diagonal` on its main diagonal.
  static Matrix Diagonal(const std::vector<Complex>& diagonal);

  std::size_t rows() const { return rows_; }
  std::size_t columns() const { return columns_; }
  bool IsSquare() const { return rows_ == columns_; }

  // Entry access (row, column), bounds-checked.
  Complex& operator()(std::size_t row, std::size_t column);
  const Complex& operator()(std::size_t row, std::size_t column) const;

  // Raw row-major entries, for fast inner loops.
  const std::vector<Complex>& entries() const { return entries_; }

  // Arithmetic. Dimensions must agree.
  Matrix operator*(const Matrix& other) const;
  Matrix operator*(Complex scalar) const;
  Matrix operator+(const Matrix& other) const;
  Matrix operator-(const Matrix& other) const;

  // Matrix-vector product: returns this * vector.
  StateVector operator*(const StateVector& vector) const;

  // Conjugate transpose (dagger).
  Matrix Adjoint() const;

  // Sum of the diagonal entries.
  Complex Trace() const;

  // Kronecker (tensor) product: this ⊗ other.
  Matrix Tensor(const Matrix& other) const;

  // Structural tests, all up to `tolerance`.
  bool IsApproximatelyEqual(const Matrix& other,
                            double tolerance = kTolerance) const;
  bool IsUnitary(double tolerance = kTolerance) const;
  bool IsHermitian(double tolerance = kTolerance) const;
  bool IsDiagonal(double tolerance = kTolerance) const;
  bool IsIdentity(double tolerance = kTolerance) const;

  // Multi-line, column-aligned text rendering for terminal output.
  std::string ToString(int precision = 4) const;

 private:
  std::size_t rows_ = 0;
  std::size_t columns_ = 0;
  std::vector<Complex> entries_;  // Row-major.
};

// Scalar on the left: scalar * matrix.
Matrix operator*(Complex scalar, const Matrix& matrix);

// Spectral decomposition of a Hermitian matrix: matrix = V diag(λ) V†.
struct EigenDecomposition {
  std::vector<double> eigenvalues;  // Ascending order.
  Matrix eigenvectors;              // Column i pairs with eigenvalues[i].
};

// Diagonalizes a Hermitian matrix with the complex Jacobi method, which is
// simple and numerically robust for the small matrices used here.
EigenDecomposition DiagonalizeHermitian(const Matrix& hermitian);

}  // namespace quantum

#endif  // NEQSIM_SIMULATOR_BACKEND_MATRIX_H_
