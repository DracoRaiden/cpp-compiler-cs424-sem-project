// PrismCC++ Example 02: Structs, 2D Matrices & IR Optimization Showcase
// Demonstrates: struct, 2D fixed arrays, 2D array parameters, nested loops,
// and optimization targets (constant folding, algebraic simplification,
// strength reduction, CSE, and dead code elimination).

struct MatrixStats {
    int trace;
    int maxVal;
    int scaledSum;
};

int computeScaledFactor(int base) {
    // Targets: Constant Folding, Copy Propagation, Algebraic Simplification, Strength Reduction, CSE, DCE
    int dead_temp = 999 * 123;
    int k = (2 + 3) * 4;              // Constant Folding -> 20
    int y = base + 0;                 // Algebraic Simplification -> base
    int z = y * 1;                    // Algebraic Simplification -> y
    int p1 = z * 8;                   // Strength Reduction -> z << 3
    int p2 = (base + k) + (base + k); // CSE on (base + k)
    return p1 + p2;
}

int sumRow(int mat[][3], int r) {
    int s = 0;
    for (int c = 0; c < 3; c++) {
        s += mat[r][c];
    }
    return s;
}

void printMatrix(int mat[][3], int rows) {
    for (int i = 0; i < rows; i++) {
        for (int j = 0; j < 3; j++) {
            cout << mat[i][j] << " ";
        }
        cout << "| rowSum=" << sumRow(mat, i) << endl;
    }
}

int main() {
    cout << "=== PrismCC++ 2D Matrix & Optimizer Demo ===" << endl;

    int grid[3][3];
    int val = 1;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            grid[i][j] = val * 2;
            val++;
        }
    }

    cout << "Matrix:" << endl;
    printMatrix(grid, 3);

    MatrixStats ms;
    ms.trace = 0;
    ms.maxVal = grid[0][0];
    ms.scaledSum = 0;
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            int cur = grid[r][c];
            if (r == c) ms.trace += cur;
            if (cur > ms.maxVal) ms.maxVal = cur;
            ms.scaledSum += cur * 4; // Strength reduction: cur << 2
        }
    }

    cout << "Trace=" << ms.trace << " Max=" << ms.maxVal
         << " ScaledSum=" << ms.scaledSum << endl;
    cout << "Optimized Factor(5)=" << computeScaledFactor(5) << endl;

    // Unreachable dead branch target for CFG pruning
    if (10 < 2) {
        cout << "NEVER_PRINTED" << endl;
    }

    return 0;
}
