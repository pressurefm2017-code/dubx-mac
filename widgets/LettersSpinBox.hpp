#ifndef LETTERS_SPIN_BOX_HPP_
#define LETTERS_SPIN_BOX_HPP_

#include <QSpinBox>

class QString;

//
// LettersSpinBox - select from consecutive letters
//
class LettersSpinBox final
  : public QSpinBox
{
  Q_OBJECT
  Q_PROPERTY (bool lowercase MEMBER lowercase_)

public:
  LettersSpinBox (QWidget * parent = nullptr)
    : QSpinBox {parent}
    , lowercase_ {false}
  {
  }

  // one value of the range shown as a word instead of a letter (DUB: -1 reads "HF"); an empty text = none
  void setSpecial (int value, QString const& text) {special_ = value; special_text_ = text; setValue (this->value ()); update ();}
  bool hasSpecial () const {return !special_text_.isEmpty ();}

  QString textFromValue (int) const override;
  QValidator::State validate (QString& input, int& pos) const override;
  int valueFromText (QString const&) const override;

private:
  bool lowercase_;
  int special_ {0};
  QString special_text_;
};

#endif
