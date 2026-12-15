#pragma once
#include <iostream>
#include <sstream>
#include <string>

template <typename T>
std::string to_string(const T& value) {
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

bool parseDecimal(const std::string &text, unsigned int maximum, unsigned int &value);
long nowMs();
std::string httpDate();
