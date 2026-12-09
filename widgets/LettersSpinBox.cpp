#include "LettersSpinBox.hpp"

#include <QString>
#include "moc_LettersSpinBox.cpp"

QString LettersSpinBox::textFromValue (int value) const
{
  if (hasSpecial () && value == special_) return special_text_;
  QString text;
  do {
    auto digit = value % 26;
    value /= 26;
    text = QChar {lowercase_ ? 'a' + digit : 'A' + digit} + text;
  } while (value);
  return text;
}

int LettersSpinBox::valueFromText (QString const& text) const
{
  if (hasSpecial () && 0 == text.compare (special_text_, Qt::CaseInsensitive)) return special_;
  int value {0};
  for (int index = text.size (); index > 0; --index)
    {
      value = value * 26 + text[index - 1].toLatin1 () - (lowercase_ ? 'a' : 'A');
    }
  return value;
}

QValidator::State LettersSpinBox::validate (QString& input, int& pos) const
{
  if (hasSpecial () && input.size () && special_text_.startsWith (input, Qt::CaseInsensitive))
    return input.size () == special_text_.size () ? QValidator::Acceptable : QValidator::Intermediate;
  return QSpinBox::validate (input, pos);
}
