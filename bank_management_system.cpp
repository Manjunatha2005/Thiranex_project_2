/*
    BANK MANAGEMENT APPLICATION
    --------------------------------------------------------
    A console-based Bank Management System in C++ that
    demonstrates object-oriented programming (encapsulation,
    inheritance, polymorphism, abstraction) combined with
    binary file handling for persistent storage.

    Features:
      1. Open a new account (Savings or Current)
      2. Deposit money
      3. Withdraw money
      4. Check balance
      5. View account details
      6. Close an account
      7. Display all accounts (Admin only)
      8. Exit

    Security notes (see README for details):
      - Every money operation requires the account's 4-digit PIN.
      - PINs are never stored in plain text; a simple deterministic
        hash is stored instead. (For a real banking system you
        would use a cryptographic hash such as bcrypt/Argon2 plus
        proper encryption at rest — this project uses a lightweight
        hash purely to demonstrate the concept within a console app.)
      - Admin-only actions require a separate admin password.

    Data Storage:
      - Binary file "accounts.dat" holds one fixed-size record per
        account, enabling fast random access for deposits/withdrawals
        (seekp directly to the record instead of rewriting the file).
      - Closing an account is a "soft delete" (an active flag is
        cleared) so historical records are preserved for auditing.
    --------------------------------------------------------
*/

#include <iostream>
#include <fstream>
#include <iomanip>
#include <cstring>
#include <memory>
#include <limits>
#include <string>

using namespace std;

const char* FILENAME     = "accounts.dat";
const string ADMIN_PASSWORD = "admin123";   // simple admin gate for demo purposes
const int STARTING_ACC_NO   = 1001;

// ===========================================================
// AccountData: fixed-size POD struct written directly to disk
// ===========================================================
struct AccountData {
    int  accountNumber;
    char name[50];
    long pinHash;
    char type;        // 'S' = Savings, 'C' = Current
    double balance;
    bool active;       // false once the account is closed
};

// ===========================================================
// Small input helpers (validated console input)
// ===========================================================
void clearInputBuffer() {
    cin.clear();
    cin.ignore(numeric_limits<streamsize>::max(), '\n');
}

int readInt(const string& prompt) {
    int value;
    while (true) {
        cout << prompt;
        cin >> value;
        if (cin.fail()) {
            cout << "Invalid input. Please enter a whole number.\n";
            clearInputBuffer();
        } else {
            clearInputBuffer();
            return value;
        }
    }
}

double readAmount(const string& prompt) {
    double value;
    while (true) {
        cout << prompt;
        cin >> value;
        if (cin.fail() || value <= 0) {
            cout << "Invalid amount. Please enter a positive number.\n";
            clearInputBuffer();
        } else {
            clearInputBuffer();
            return value;
        }
    }
}

void readLine(const string& prompt, char* buffer, int size) {
    cout << prompt;
    cin.getline(buffer, size);
    while (strlen(buffer) == 0) {
        cout << "This field cannot be empty. " << prompt;
        cin.getline(buffer, size);
    }
}

// Reads a PIN as a string and validates it is exactly 4 digits.
string readPin(const string& prompt) {
    string pin;
    while (true) {
        cout << prompt;
        cin >> pin;
        clearInputBuffer();
        bool valid = (pin.size() == 4);
        for (char c : pin) {
            if (!isdigit(static_cast<unsigned char>(c))) valid = false;
        }
        if (valid) return pin;
        cout << "PIN must be exactly 4 digits.\n";
    }
}

// Very lightweight, deterministic "hash" so the PIN is not stored
// in plain text inside accounts.dat. NOT cryptographically secure -
// a real system must use a proper salted hash (e.g. bcrypt/Argon2).
long hashPin(const string& pin) {
    long h = 0;
    for (char c : pin) {
        h = h * 131 + static_cast<unsigned char>(c) + 17;
    }
    return h;
}

// ===========================================================
// Account hierarchy (OOP: abstraction + inheritance + polymorphism)
// ===========================================================
class Account {
protected:
    AccountData data;

public:
    explicit Account(const AccountData& d) : data(d) {}
    virtual ~Account() = default;

    // Each account type defines its own floor balance:
    //   - Savings: cannot go below a minimum balance (e.g. 500)
    //   - Current: allowed to go negative up to an overdraft limit
    virtual double minBalanceFloor() const = 0;
    virtual string typeName() const = 0;
    virtual double interestRate() const = 0; // 0 for current accounts

    void deposit(double amount) {
        data.balance += amount;
    }

    // Returns true and applies the withdrawal if funds/overdraft allow it.
    bool withdraw(double amount, string& errorMsg) {
        if (data.balance - amount < minBalanceFloor()) {
            errorMsg = "Insufficient funds. This " + typeName() +
                       " account cannot go below its allowed limit.";
            return false;
        }
        data.balance -= amount;
        return true;
    }

    int accountNumber() const { return data.accountNumber; }
    string name() const { return data.name; }
    double balance() const { return data.balance; }
    long pinHash() const { return data.pinHash; }
    bool isActive() const { return data.active; }
    void deactivate() { data.active = false; }
    AccountData raw() const { return data; }
};

class SavingsAccount : public Account {
public:
    explicit SavingsAccount(const AccountData& d) : Account(d) {}
    double minBalanceFloor() const override { return 500.0; }
    string typeName() const override { return "Savings"; }
    double interestRate() const override { return 4.0; } // % per annum, for display only
};

class CurrentAccount : public Account {
public:
    explicit CurrentAccount(const AccountData& d) : Account(d) {}
    double minBalanceFloor() const override { return -5000.0; } // overdraft limit
    string typeName() const override { return "Current"; }
    double interestRate() const override { return 0.0; }
};

// Factory: builds the right derived object from a raw file record.
unique_ptr<Account> makeAccount(const AccountData& d) {
    if (d.type == 'S') return make_unique<SavingsAccount>(d);
    return make_unique<CurrentAccount>(d);
}

// ===========================================================
// BankManager: owns all file I/O and menu-driven operations
// ===========================================================
class BankManager {
public:
    void createAccount();
    void deposit();
    void withdraw();
    void checkBalance();
    void viewDetails();
    void closeAccount();
    void displayAllAccounts();

private:
    int nextAccountNumber();
    // Finds an active account by number; also returns its byte
    // position in the file so callers can overwrite it in place.
    bool findAccount(int accNo, AccountData& outData, streampos& outPos);
    bool authenticate(const AccountData& acc);
    void printAccountDetails(const Account& acc);
};

int BankManager::nextAccountNumber() {
    ifstream inFile(FILENAME, ios::binary);
    if (!inFile) return STARTING_ACC_NO;

    AccountData d;
    int maxAcc = STARTING_ACC_NO - 1;
    while (inFile.read(reinterpret_cast<char*>(&d), sizeof(AccountData))) {
        if (d.accountNumber > maxAcc) maxAcc = d.accountNumber;
    }
    inFile.close();
    return maxAcc + 1;
}

bool BankManager::findAccount(int accNo, AccountData& outData, streampos& outPos) {
    fstream file(FILENAME, ios::binary | ios::in);
    if (!file) return false;

    AccountData d;
    while (file.read(reinterpret_cast<char*>(&d), sizeof(AccountData))) {
        if (d.accountNumber == accNo && d.active) {
            outData = d;
            outPos = file.tellg() - static_cast<streamoff>(sizeof(AccountData));
            file.close();
            return true;
        }
    }
    file.close();
    return false;
}

bool BankManager::authenticate(const AccountData& acc) {
    string pin = readPin("Enter 4-digit PIN: ");
    if (hashPin(pin) != acc.pinHash) {
        cout << "Incorrect PIN. Access denied.\n";
        return false;
    }
    return true;
}

void BankManager::printAccountDetails(const Account& acc) {
    cout << fixed << setprecision(2);
    cout << "\n--------------------------------------\n";
    cout << "Account Number : " << acc.accountNumber() << "\n";
    cout << "Holder Name    : " << acc.name() << "\n";
    cout << "Account Type   : " << acc.typeName() << "\n";
    if (acc.typeName() == "Savings")
        cout << "Interest Rate  : " << acc.interestRate() << "% p.a.\n";
    else
        cout << "Overdraft Limit: 5000.00\n";
    cout << "Balance        : " << acc.balance() << "\n";
    cout << "--------------------------------------\n";
}

// -----------------------------------------------------------
// 1. Create Account
// -----------------------------------------------------------
void BankManager::createAccount() {
    cout << "\n----- Open New Account -----\n";

    AccountData d{};
    d.accountNumber = nextAccountNumber();

    readLine("Enter Full Name: ", d.name, sizeof(d.name));

    cout << "Select Account Type:\n  1. Savings\n  2. Current\n";
    int typeChoice = readInt("Enter choice (1-2): ");
    d.type = (typeChoice == 2) ? 'C' : 'S';

    string pin = readPin("Set a 4-digit PIN: ");
    string confirmPin = readPin("Confirm 4-digit PIN: ");
    if (pin != confirmPin) {
        cout << "PINs do not match. Account creation cancelled.\n";
        return;
    }
    d.pinHash = hashPin(pin);

    double opening = readAmount("Enter opening deposit amount: ");
    unique_ptr<Account> acc = makeAccount(d);
    double floor = acc->minBalanceFloor();
    if (acc->typeName() == "Savings" && opening < floor) {
        cout << "Opening deposit must be at least " << floor
             << " for a Savings account. Account creation cancelled.\n";
        return;
    }
    d.balance = opening;
    d.active = true;

    ofstream outFile(FILENAME, ios::binary | ios::app);
    if (!outFile) {
        cout << "Error: Could not open the accounts file for writing.\n";
        return;
    }
    outFile.write(reinterpret_cast<char*>(&d), sizeof(AccountData));
    outFile.close();

    cout << "\nAccount created successfully!\n";
    cout << "Your Account Number is: " << d.accountNumber
         << "  (keep this and your PIN safe)\n";
}

// -----------------------------------------------------------
// 2. Deposit
// -----------------------------------------------------------
void BankManager::deposit() {
    int accNo = readInt("\nEnter Account Number: ");
    AccountData d;
    streampos pos;

    if (!findAccount(accNo, d, pos)) {
        cout << "Account not found or has been closed.\n";
        return;
    }
    if (!authenticate(d)) return;

    double amount = readAmount("Enter deposit amount: ");
    unique_ptr<Account> acc = makeAccount(d);
    acc->deposit(amount);
    AccountData updated = acc->raw();

    fstream file(FILENAME, ios::binary | ios::in | ios::out);
    file.seekp(pos);
    file.write(reinterpret_cast<char*>(&updated), sizeof(AccountData));
    file.close();

    cout << fixed << setprecision(2);
    cout << "Deposit successful. New balance: " << updated.balance << "\n";
}

// -----------------------------------------------------------
// 3. Withdraw
// -----------------------------------------------------------
void BankManager::withdraw() {
    int accNo = readInt("\nEnter Account Number: ");
    AccountData d;
    streampos pos;

    if (!findAccount(accNo, d, pos)) {
        cout << "Account not found or has been closed.\n";
        return;
    }
    if (!authenticate(d)) return;

    double amount = readAmount("Enter withdrawal amount: ");
    unique_ptr<Account> acc = makeAccount(d);

    string errorMsg;
    if (!acc->withdraw(amount, errorMsg)) {
        cout << errorMsg << "\n";
        return;
    }
    AccountData updated = acc->raw();

    fstream file(FILENAME, ios::binary | ios::in | ios::out);
    file.seekp(pos);
    file.write(reinterpret_cast<char*>(&updated), sizeof(AccountData));
    file.close();

    cout << fixed << setprecision(2);
    cout << "Withdrawal successful. New balance: " << updated.balance << "\n";
}

// -----------------------------------------------------------
// 4. Check Balance
// -----------------------------------------------------------
void BankManager::checkBalance() {
    int accNo = readInt("\nEnter Account Number: ");
    AccountData d;
    streampos pos;

    if (!findAccount(accNo, d, pos)) {
        cout << "Account not found or has been closed.\n";
        return;
    }
    if (!authenticate(d)) return;

    cout << fixed << setprecision(2);
    cout << "Current Balance: " << d.balance << "\n";
}

// -----------------------------------------------------------
// 5. View Full Details
// -----------------------------------------------------------
void BankManager::viewDetails() {
    int accNo = readInt("\nEnter Account Number: ");
    AccountData d;
    streampos pos;

    if (!findAccount(accNo, d, pos)) {
        cout << "Account not found or has been closed.\n";
        return;
    }
    if (!authenticate(d)) return;

    unique_ptr<Account> acc = makeAccount(d);
    printAccountDetails(*acc);
}

// -----------------------------------------------------------
// 6. Close Account (soft delete)
// -----------------------------------------------------------
void BankManager::closeAccount() {
    int accNo = readInt("\nEnter Account Number to close: ");
    AccountData d;
    streampos pos;

    if (!findAccount(accNo, d, pos)) {
        cout << "Account not found or already closed.\n";
        return;
    }
    if (!authenticate(d)) return;

    if (d.balance != 0.0) {
        cout << fixed << setprecision(2);
        cout << "This account still has a balance of " << d.balance
             << ". Please withdraw the full amount before closing.\n";
        return;
    }

    d.active = false;
    fstream file(FILENAME, ios::binary | ios::in | ios::out);
    file.seekp(pos);
    file.write(reinterpret_cast<char*>(&d), sizeof(AccountData));
    file.close();

    cout << "Account closed successfully.\n";
}

// -----------------------------------------------------------
// 7. Display All Accounts (Admin only)
// -----------------------------------------------------------
void BankManager::displayAllAccounts() {
    string pass;
    cout << "\nEnter Admin Password: ";
    cin >> pass;
    clearInputBuffer();
    if (pass != ADMIN_PASSWORD) {
        cout << "Incorrect admin password. Access denied.\n";
        return;
    }

    ifstream inFile(FILENAME, ios::binary);
    if (!inFile) {4
        cout << "No accounts found.\n";
        return;
    }

    AccountData d;
    bool found = false;

    cout << "\n----- All Active Accounts -----\n";
    cout << left
         << setw(10) << "Acc No"
         << setw(22) << "Name"
         << setw(10) << "Type"
         << setw(12) << "Balance" << "\n";
    cout << string(54, '-') << "\n";

    while (inFile.read(reinterpret_cast<char*>(&d), sizeof(AccountData))) {
        if (!d.active) continue;
        found = true;
        cout << left
             << setw(10) << d.accountNumber
             << setw(22) << d.name
             << setw(10) << (d.type == 'S' ? "Savings" : "Current")
             << setw(12) << fixed << setprecision(2) << d.balance << "\n";
    }
    inFile.close();

    if (!found) cout << "No active accounts found.\n";
}

// ===========================================================
// Menu
// ===========================================================
void showMenu() {
    cout << "\n==========================================\n";
    cout << "        BANK MANAGEMENT APPLICATION\n";
    cout << "==========================================\n";
    cout << "1. Open New Account\n";
    cout << "2. Deposit Money\n";
    cout << "3. Withdraw Money\n";
    cout << "4. Check Balance\n";
    cout << "5. View Account Details\n";
    cout << "6. Close Account\n";
    cout << "7. Display All Accounts (Admin)\n";
    cout << "8. Exit\n";
    cout << "==========================================\n";
}

int main() {
    BankManager bank;
    int choice;

    cout << "Welcome to the Bank Management Application!\n";
    cout << "Account data is stored persistently in '" << FILENAME << "'.\n";

    do {
        showMenu();
        choice = readInt("Enter your choice (1-8): ");

        switch (choice) {
            case 1: bank.createAccount();     break;
            case 2: bank.deposit();           break;
            case 3: bank.withdraw();          break;
            case 4: bank.checkBalance();      break;
            case 5: bank.viewDetails();       break;
            case 6: bank.closeAccount();      break;
            case 7: bank.displayAllAccounts(); break;
            case 8: cout << "\nThank you for banking with us. Goodbye!\n"; break;
            default: cout << "\nInvalid choice. Please select a number between 1 and 8.\n";
        }

    } while (choice != 8);

    return 0;
}
