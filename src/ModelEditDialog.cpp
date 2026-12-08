#include "ModelEditDialog.h"

#include <FluLineEdit.h>
#include <FluSpinBox.h>

ModelEditDialog::ModelEditDialog(Field field, const QString& title, const QString& info, const QString& textValue,
                                 int intValue, QWidget* parent)
    : FluMessageBox(title, info, parent), m_field(field)
{
    // The base sizes its card for two text lines only; the input row needs room.
    // (m_widget is protected; the box layout re-centres it automatically.)
    m_widget->setFixedSize(340, 250);

    // The base button texts are English literals under the submodule's own tr()
    // context, which this app never translates. Relabel them in OUR context so
    // they follow the UI language like every other string.
    m_okButton->setText(tr("确定"));
    m_cancelButton->setText(tr("取消"));

    // The content layout is [title, info(stretch)]; append the field control
    // under a small gap so it does not sit flush against the hint text.
    m_contentWidgetLayout->addSpacing(12);
    if (m_field == Field::Context) {
        m_spin = new FluSpinBox(m_contentWidget);
        m_spin->setRange(512, 1048576);
        m_spin->setSingleStep(512);
        m_spin->setValue(intValue);
        m_contentWidgetLayout->addWidget(m_spin);
        // No Enter-to-commit here: QAbstractSpinBox (Qt 6.9) exposes no
        // returnPressed signal, and editingFinished would fire on any focus
        // loss. 确定/取消 are the only commit paths for this field.
        m_spin->setFocus();
    }
    else {
        m_edit = new FluLineEdit(m_contentWidget);
        if (m_field == Field::Url) {
            // Same example-URL placeholder as the settings row used before: an
            // example, not UI copy, so it stays a literal.
            m_edit->setPlaceholderText(QStringLiteral("https://api.example.com/v1"));
        }
        else if (m_field == Field::Key) {
            // Only the secret is masked. Field::Name is a plain model id, so it
            // gets neither a placeholder nor password echo.
            m_edit->setEchoMode(QLineEdit::Password);
        }
        m_edit->setClearButtonEnabled(true);
        m_edit->setText(textValue);
        m_contentWidgetLayout->addWidget(m_edit);
        connect(m_edit, &QLineEdit::returnPressed, this, &QDialog::accept);
        m_edit->setFocus();
    }
    m_contentWidgetLayout->addSpacing(12);
}

QString ModelEditDialog::textValue() const
{
    return m_edit ? m_edit->text().trimmed() : QString();
}

int ModelEditDialog::intValue() const
{
    return m_spin ? m_spin->value() : 0;
}
