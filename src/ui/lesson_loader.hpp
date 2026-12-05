#pragma once
// Reads lessons.json (Qt's JSON parser; the app layer itself stays Qt-free).

#include <QString>

#include <expected>
#include <string>
#include <vector>

#include "app/lesson.hpp"

std::expected<std::vector<chess::Lesson>, std::string> loadLessons(const QString& path);
