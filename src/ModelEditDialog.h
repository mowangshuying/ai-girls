#pragma once

#include <FluMessageBox.h>

class FluLineEdit;
class FluSpinBox;

// Modal editor for one model-access setting, built on the submodule's
// FluMessageBox (title / hint / ok-cancel row / window-wide mask). Subclassing
// rather than re-implementing is deliberate: the box visuals come from the
// submodule's FluMessageBox.qss, whose type selector also matches this derived
// class, and the inherited mask/resize/eventFilter behaviour needs no copy.
// The protected layout members are used to (a) relabel the buttons in our own
// tr() context and (b) insert the single input control for the field.
//
// Nothing here contacts a model or the network: the dialog only edits values
// that the caller then persists through appConfig (AGENTS.md 项目定位: 用户自备、
// 可关、断网即静默 -- this is the config entry, not the capability).
class ModelEditDialog : public FluMessageBox
{
    Q_OBJECT
public:
    enum class Field
    {
        Url,     // FluLineEdit, plain echo
        Key,     // FluLineEdit, password echo
        Name,    // FluLineEdit, plain echo, no placeholder (the model id)
        Context, // FluSpinBox, 512..1048576
    };

    // parent must be non-null (base contract: it covers and tracks that window).
    // textValue/intValue seed the control depending on Field.
    ModelEditDialog(Field field, const QString& title, const QString& info, const QString& textValue,
                    int intValue, QWidget* parent);

    // Read back after exec() == Accepted.
    QString textValue() const;
    int intValue() const;

private:
    Field m_field;
    FluLineEdit* m_edit = nullptr; // Url / Key / Name
    FluSpinBox* m_spin = nullptr;  // Context
};
