// PrismCC++ Example 01: OOP Student Grading System
// Demonstrates: class, private/public access control, constructor, member methods,
// array of objects, implicit 'this' resolution, float widening, loops & conditionals.

const int PASS_THRESHOLD = 50;

class Student {
private:
    int id;
    int scores[3];
    float bonus;

public:
    Student(int sid, int s0, int s1, int s2, float b) {
        id = sid;
        scores[0] = s0;
        scores[1] = s1;
        scores[2] = s2;
        bonus = b;
    }

    int getId() {
        return id;
    }

    int totalScore() {
        int sum = 0;
        for (int i = 0; i < 3; i++) {
            sum += scores[i];
        }
        return sum;
    }

    float average() {
        // Implicit int -> float widening on division and addition
        return (totalScore() / 3.0) + bonus;
    }

    char letterGrade() {
        float avg = average();
        if (avg >= 85.0) {
            return 'A';
        } else if (avg >= 70.0) {
            return 'B';
        } else if (avg >= PASS_THRESHOLD) {
            return 'C';
        } else {
            return 'F';
        }
    }

    void printReport() {
        cout << "Student #" << id
             << " | Total=" << totalScore()
             << " | Avg=" << average()
             << " | Grade=" << letterGrade() << endl;
    }
};

int main() {
    cout << "=== PrismCC++ OOP Student Grading ===" << endl;

    Student s1(101, 88, 92, 85, 1.5);
    Student s2(102, 72, 68, 75, 2.0);
    Student s3(103, 45, 50, 42, 0.0);

    Student roster[3];
    roster[0] = s1;
    roster[1] = s2;
    roster[2] = s3;

    int passed = 0;
    for (int i = 0; i < 3; i++) {
        roster[i].printReport();
        if (roster[i].average() >= PASS_THRESHOLD) {
            passed++;
        }
    }

    cout << "Passed: " << passed << " / 3" << endl;
    return 0;
}
