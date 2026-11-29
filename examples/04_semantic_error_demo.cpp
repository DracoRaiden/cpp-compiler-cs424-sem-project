// PrismCC++ Example 04: Semantic Error Diagnostics Demo
// Intentionally triggers: private field access, private method access,
// const immutability violation, type mismatch, undeclared variable, and invalid break.

class Vault {
private:
    int secretPin;
    void resetPin(int p) {
        secretPin = p;
    }
public:
    Vault(int p) {
        secretPin = p;
    }
};

int main() {
    const int LIMIT = 100;
    LIMIT = 200;               // Error: const violation

    Vault v(1234);
    int leaked = v.secretPin;  // Error: private field access
    v.resetPin(9999);          // Error: private method access

    int bad = 3.14;            // Error: narrowing float -> int
    unknownVar = 5;            // Error: undeclared identifier
    break;                     // Error: break outside loop

    return 0;
}
