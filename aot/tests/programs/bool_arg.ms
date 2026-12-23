def negate(b : Bool) : Bool {
    if (b) {
        return false;
    }
    return true;
}

print(negate(true));
print(negate(false));
