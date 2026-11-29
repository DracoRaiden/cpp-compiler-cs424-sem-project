// PrismCC++ Example 03: Recursive Algorithms & Bank Ledger Class
// Demonstrates: recursion (factorial, Fibonacci, binary search),
// OOP BankAccount class with private balance, conditionals, do-while & while loops.

class BankAccount {
private:
    int accountNo;
    int balance;
    int txCount;

public:
    BankAccount(int no, int initial) {
        accountNo = no;
        balance = initial;
        txCount = 0;
    }

    void deposit(int amount) {
        if (amount > 0) {
            balance += amount;
            txCount++;
        }
    }

    bool withdraw(int amount) {
        if (amount > 0 && amount <= balance) {
            balance -= amount;
            txCount++;
            return true;
        }
        return false;
    }

    int getBalance() {
        return balance;
    }

    void printSummary() {
        cout << "Account #" << accountNo
             << " | Balance=" << balance
             << " | Transactions=" << txCount << endl;
    }
};

int factorial(int n) {
    if (n <= 1) {
        return 1;
    }
    return n * factorial(n - 1);
}

int fibonacci(int n) {
    if (n <= 1) {
        return n;
    }
    return fibonacci(n - 1) + fibonacci(n - 2);
}

int binarySearch(int arr[], int low, int high, int target) {
    if (low > high) {
        return -1;
    }
    int mid = low + (high - low) / 2;
    if (arr[mid] == target) {
        return mid;
    }
    if (arr[mid] > target) {
        return binarySearch(arr, low, mid - 1, target);
    }
    return binarySearch(arr, mid + 1, high, target);
}

int main() {
    cout << "=== PrismCC++ Recursion & Bank Ledger ===" << endl;

    BankAccount acc(9001, 1000);
    acc.deposit(500);
    bool ok1 = acc.withdraw(350);
    bool ok2 = acc.withdraw(5000);
    cout << "Withdraw 350 ok=" << ok1 << " | Withdraw 5000 ok=" << ok2 << endl;
    acc.printSummary();

    cout << "factorial(6)=" << factorial(6) << endl;
    cout << "fibonacci(10)=" << fibonacci(10) << endl;

    int sorted[7];
    int i = 0;
    do {
        sorted[i] = (i + 1) * 10;
        i++;
    } while (i < 7);

    int idx40 = binarySearch(sorted, 0, 6, 40);
    int idx99 = binarySearch(sorted, 0, 6, 99);
    cout << "binarySearch(40)=" << idx40 << " | binarySearch(99)=" << idx99 << endl;

    return 0;
}
