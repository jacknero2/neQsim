#include "simulator_backend/matrix.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <utility>

namespace quantum {

Matrix::Matrix(std::size_t rows, std::size_t columns)
    : rows_(rows), columns_(columns), entries_(rows * columns) {}

Matrix::Matrix(std::size_t rows, std::size_t columns,
               std::initializer_list<Complex> entries)
    : rows_(rows), columns_(columns), entries_(entries) {
  QUANTUM_CHECK(entries_.size() == rows * columns,
                "Matrix expects " + std::to_string(rows * columns) +
                    " entries, got " + std::to_string(entries_.size()));
}

Matrix Matrix::Identity(std::size_t dimension) {
  Matrix identity(dimension, dimension);
  for (std::size_t i = 0; i < dimension; ++i) identity(i, i) = 1.0;
  return identity;
}

Matrix Matrix::Diagonal(const std::vector<Complex>& diagonal) {
  Matrix result(diagonal.size(), diagonal.size());
  for (std::size_t i = 0; i < diagonal.size(); ++i) result(i, i) = diagonal[i];
  return result;
}

Complex& Matrix::operator()(std::size_t row, std::size_t column) {
  QUANTUM_CHECK(row < rows_ && column < columns_, "Matrix index out of range");
  return entries_[row * columns_ + column];
}

const Complex& Matrix::operator()(std::size_t row, std::size_t column) const {
  QUANTUM_CHECK(row < rows_ && column < columns_, "Matrix index out of range");
  return entries_[row * columns_ + column];
}

Matrix Matrix::operator*(const Matrix& other) const {
  QUANTUM_CHECK(columns_ == other.rows_,
                "Matrix product dimension mismatch");
  Matrix product(rows_, other.columns_);
  // i-k-j loop order walks both operands row-major for cache friendliness.
  for (std::size_t i = 0; i < rows_; ++i) {
    for (std::size_t k = 0; k < columns_; ++k) {
      const Complex left = entries_[i * columns_ + k];
      if (left == Complex(0.0)) continue;
      for (std::size_t j = 0; j < other.columns_; ++j) {
        product.entries_[i * other.columns_ + j] +=
            left * other.entries_[k * other.columns_ + j];
      }
    }
  }
  return product;
}

Matrix Matrix::operator*(Complex scalar) const {
  Matrix result = *this;
  for (Complex& entry : result.entries_) entry *= scalar;
  return result;
}

Matrix Matrix::operator+(const Matrix& other) const {
  QUANTUM_CHECK(rows_ == other.rows_ && columns_ == other.columns_,
                "Matrix sum dimension mismatch");
  Matrix result = *this;
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    result.entries_[i] += other.entries_[i];
  }
  return result;
}

Matrix Matrix::operator-(const Matrix& other) const {
  return *this + other * Complex(-1.0);
}

StateVector Matrix::operator*(const StateVector& vector) const {
  QUANTUM_CHECK(columns_ == vector.size(),
                "Matrix-vector product dimension mismatch");
  StateVector result(rows_);
  for (std::size_t i = 0; i < rows_; ++i) {
    Complex sum = 0.0;
    for (std::size_t j = 0; j < columns_; ++j) {
      sum += entries_[i * columns_ + j] * vector[j];
    }
    result[i] = sum;
  }
  return result;
}

Matrix Matrix::Adjoint() const {
  Matrix adjoint(columns_, rows_);
  for (std::size_t i = 0; i < rows_; ++i) {
    for (std::size_t j = 0; j < columns_; ++j) {
      adjoint(j, i) = std::conj(entries_[i * columns_ + j]);
    }
  }
  return adjoint;
}

Complex Matrix::Trace() const {
  QUANTUM_CHECK(IsSquare(), "Trace requires a square matrix");
  Complex trace = 0.0;
  for (std::size_t i = 0; i < rows_; ++i) trace += entries_[i * columns_ + i];
  return trace;
}

Matrix Matrix::Tensor(const Matrix& other) const {
  Matrix product(rows_ * other.rows_, columns_ * other.columns_);
  for (std::size_t i = 0; i < rows_; ++i) {
    for (std::size_t j = 0; j < columns_; ++j) {
      const Complex left = entries_[i * columns_ + j];
      if (left == Complex(0.0)) continue;
      for (std::size_t k = 0; k < other.rows_; ++k) {
        for (std::size_t l = 0; l < other.columns_; ++l) {
          product(i * other.rows_ + k, j * other.columns_ + l) =
              left * other.entries_[k * other.columns_ + l];
        }
      }
    }
  }
  return product;
}

bool Matrix::IsApproximatelyEqual(const Matrix& other,
                                  double tolerance) const {
  if (rows_ != other.rows_ || columns_ != other.columns_) return false;
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    if (std::abs(entries_[i] - other.entries_[i]) > tolerance) return false;
  }
  return true;
}

bool Matrix::IsUnitary(double tolerance) const {
  return IsSquare() &&
         (Adjoint() * *this).IsApproximatelyEqual(Identity(rows_), tolerance);
}

bool Matrix::IsHermitian(double tolerance) const {
  return IsSquare() && IsApproximatelyEqual(Adjoint(), tolerance);
}

bool Matrix::IsDiagonal(double tolerance) const {
  if (!IsSquare()) return false;
  for (std::size_t i = 0; i < rows_; ++i) {
    for (std::size_t j = 0; j < columns_; ++j) {
      if (i != j && std::abs(entries_[i * columns_ + j]) > tolerance) {
        return false;
      }
    }
  }
  return true;
}

bool Matrix::IsIdentity(double tolerance) const {
  return IsSquare() && IsApproximatelyEqual(Identity(rows_), tolerance);
}

std::string Matrix::ToString(int precision) const {
  // Format every entry first so each column can be padded to its width.
  std::vector<std::string> texts(entries_.size());
  std::vector<std::size_t> column_widths(columns_, 1);
  for (std::size_t i = 0; i < rows_; ++i) {
    for (std::size_t j = 0; j < columns_; ++j) {
      std::string& text = texts[i * columns_ + j];
      text = FormatComplex(entries_[i * columns_ + j], precision);
      column_widths[j] = std::max(column_widths[j], text.size());
    }
  }
  std::string result;
  for (std::size_t i = 0; i < rows_; ++i) {
    result += "[ ";
    for (std::size_t j = 0; j < columns_; ++j) {
      const std::string& text = texts[i * columns_ + j];
      result += std::string(column_widths[j] - text.size(), ' ') + text;
      result += (j + 1 < columns_) ? "  " : " ]\n";
    }
  }
  return result;
}

Matrix operator*(Complex scalar, const Matrix& matrix) {
  return matrix * scalar;
}

EigenDecomposition DiagonalizeHermitian(const Matrix& hermitian) {
  QUANTUM_CHECK(hermitian.IsHermitian(1e-7),
                "DiagonalizeHermitian requires a Hermitian matrix");
  const std::size_t dimension = hermitian.rows();
  Matrix working = hermitian;  // Driven toward diagonal form.
  Matrix eigenvectors = Matrix::Identity(dimension);

  constexpr int kMaximumSweeps = 100;
  for (int sweep = 0; sweep < kMaximumSweeps; ++sweep) {
    double off_diagonal_norm = 0.0;
    for (std::size_t p = 0; p < dimension; ++p) {
      for (std::size_t q = p + 1; q < dimension; ++q) {
        off_diagonal_norm += std::norm(working(p, q));
      }
    }
    if (off_diagonal_norm < 1e-28) break;

    for (std::size_t p = 0; p < dimension; ++p) {
      for (std::size_t q = p + 1; q < dimension; ++q) {
        const Complex off_diagonal = working(p, q);
        const double magnitude = std::abs(off_diagonal);
        if (magnitude < 1e-15) continue;

        // Rotation U = diag(1, e^{-i phase}) * real Givens rotation, which
        // zeroes entry (p, q) of U† A U.
        const Complex phase = off_diagonal / magnitude;  // e^{i phi}
        const double angle =
            0.5 * std::atan2(2.0 * magnitude,
                             working(p, p).real() - working(q, q).real());
        const double cosine = std::cos(angle);
        const double sine = std::sin(angle);
        const Complex sine_phase_conjugate = sine * std::conj(phase);
        const Complex cosine_phase_conjugate = cosine * std::conj(phase);

        // Column update: A <- A U and V <- V U.
        for (std::size_t k = 0; k < dimension; ++k) {
          const Complex column_p = working(k, p);
          const Complex column_q = working(k, q);
          working(k, p) = cosine * column_p + sine_phase_conjugate * column_q;
          working(k, q) = -sine * column_p + cosine_phase_conjugate * column_q;

          const Complex vector_p = eigenvectors(k, p);
          const Complex vector_q = eigenvectors(k, q);
          eigenvectors(k, p) =
              cosine * vector_p + sine_phase_conjugate * vector_q;
          eigenvectors(k, q) =
              -sine * vector_p + cosine_phase_conjugate * vector_q;
        }
        // Row update: A <- U† A.
        for (std::size_t k = 0; k < dimension; ++k) {
          const Complex row_p = working(p, k);
          const Complex row_q = working(q, k);
          working(p, k) = cosine * row_p + sine * phase * row_q;
          working(q, k) = -sine * row_p + cosine * phase * row_q;
        }
        working(p, q) = 0.0;
        working(q, p) = 0.0;
      }
    }
  }

  // Sort eigenpairs by ascending eigenvalue.
  std::vector<std::size_t> order(dimension);
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::sort(order.begin(), order.end(),
            [&working](std::size_t left, std::size_t right) {
              return working(left, left).real() < working(right, right).real();
            });

  EigenDecomposition decomposition;
  decomposition.eigenvectors = Matrix(dimension, dimension);
  for (std::size_t column = 0; column < dimension; ++column) {
    const std::size_t source = order[column];
    decomposition.eigenvalues.push_back(working(source, source).real());
    for (std::size_t row = 0; row < dimension; ++row) {
      decomposition.eigenvectors(row, column) = eigenvectors(row, source);
    }
  }
  return decomposition;
}

}  // namespace quantum
