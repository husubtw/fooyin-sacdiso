/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Fooyin
 * Copyright © 2026, fooyin contributors
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "sacdisosettingsdialog.h"

#include "sacdisosettings.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin::SacdIso {
SacdIsoSettingsDialog::SacdIsoSettingsDialog(QWidget* parent)
    : QDialog{parent}
    , m_rate{new QComboBox(this)}
    , m_outputFormat{new QComboBox(this)}
    , m_lpf{new QComboBox(this)}
    , m_gain{new QDoubleSpinBox(this)}
    , m_gainWithRg{new QCheckBox(tr("Apply gain when ReplayGain is present"), this)}
    , m_lfe{new QComboBox(this)}
    , m_logOverloads{new QCheckBox(tr("Log overloads"), this)}
    , m_areas{new QComboBox(this)}
    , m_textLanguage{new QComboBox(this)}
    , m_editedMaster{new QCheckBox(tr("Edited Master playback"), this)}
    , m_editableTags{new QCheckBox(tr("Editable tags (XML metabase)"), this)}
    , m_storeTagsWithIso{new QCheckBox(tr("Store tags with ISO (.xml alongside image)"), this)}
    , m_linkedTags{new QCheckBox(tr("Linked 2CH/MCH tags"), this)}
{
    setWindowTitle(tr("SACD ISO Settings"));
    setMinimumWidth(440);

    auto* buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, this);
    QObject::connect(buttons, &QDialogButtonBox::accepted, this, &SacdIsoSettingsDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &SacdIsoSettingsDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::clicked, this, [this, buttons](QAbstractButton* button) {
        if(button == buttons->button(QDialogButtonBox::RestoreDefaults)) {
            restoreDefaults();
        }
    });

    // 1. Output (PCM)
    auto* outputGroup  = new QGroupBox(tr("Output (PCM)"), this);
    auto* outputLayout = new QGridLayout(outputGroup);

    m_rate->addItem(tr("384.0 kHz"), 384000);
    m_rate->addItem(tr("352.8 kHz"), 352800);
    m_rate->addItem(tr("192.0 kHz"), 192000);
    m_rate->addItem(tr("176.4 kHz"), 176400);
    m_rate->addItem(tr("96.0 kHz"), 96000);
    m_rate->addItem(tr("88.2 kHz"), 88200);
    m_rate->addItem(tr("48.0 kHz"), 48000);
    m_rate->addItem(tr("44.1 kHz"), 44100);

    m_outputFormat->addItem(tr("32-bit float"), false);
    m_outputFormat->addItem(tr("64-bit float"), true);

    m_lpf->addItem(tr("Off (Resampler default)"), 0);
    m_lpf->addItem(tr("50 kHz (Scarletbook)"), 50000);
    m_lpf->addItem(tr("40 kHz"), 40000);
    m_lpf->addItem(tr("30 kHz"), 30000);

    m_gain->setRange(-24.0, 24.0);
    m_gain->setSingleStep(0.5);
    m_gain->setDecimals(1);
    m_gain->setSuffix(u" dB"_s);

    m_lfe->addItem(tr("-10 dB"), -10.0);
    m_lfe->addItem(tr("0 dB (Unchanged)"), 0.0);
    m_lfe->addItem(tr("+10 dB"), 10.0);

    int row{0};
    outputLayout->addWidget(new QLabel(tr("PCM sample rate") + u":"_s, this), row, 0);
    outputLayout->addWidget(m_rate, row++, 1);
    outputLayout->addWidget(new QLabel(tr("Output format") + u":"_s, this), row, 0);
    outputLayout->addWidget(m_outputFormat, row++, 1);
    outputLayout->addWidget(new QLabel(tr("Ultrasonic filter") + u":"_s, this), row, 0);
    outputLayout->addWidget(m_lpf, row++, 1);
    outputLayout->addWidget(new QLabel(tr("Gain") + u":"_s, this), row, 0);
    outputLayout->addWidget(m_gain, row++, 1);
    outputLayout->addWidget(m_gainWithRg, row++, 0, 1, 2);
    outputLayout->addWidget(new QLabel(tr("LFE adjust") + u":"_s, this), row, 0);
    outputLayout->addWidget(m_lfe, row++, 1);
    outputLayout->addWidget(m_logOverloads, row++, 0, 1, 2);
    outputLayout->setColumnStretch(1, 1);

    // 2. Input / Playback
    auto* inputGroup  = new QGroupBox(tr("Input / Playback"), this);
    auto* inputLayout = new QGridLayout(inputGroup);

    m_areas->addItem(tr("Stereo and multichannel"), static_cast<int>(AreaSelection::Both));
    m_areas->addItem(tr("Stereo only"), static_cast<int>(AreaSelection::StereoOnly));
    m_areas->addItem(tr("Multichannel only"), static_cast<int>(AreaSelection::MultichannelOnly));

    m_textLanguage->addItem(tr("Default (Disc channel 1)"), u""_s);
    m_textLanguage->addItem(tr("System locale"), u"auto"_s);
    m_textLanguage->addItem(tr("English (en)"), u"en"_s);
    m_textLanguage->addItem(tr("Japanese (ja)"), u"ja"_s);
    m_textLanguage->addItem(tr("German (de)"), u"de"_s);
    m_textLanguage->addItem(tr("French (fr)"), u"fr"_s);
    m_textLanguage->addItem(tr("Spanish (es)"), u"es"_s);
    m_textLanguage->addItem(tr("Italian (it)"), u"it"_s);
    m_textLanguage->addItem(tr("Chinese (zh)"), u"zh"_s);
    m_textLanguage->addItem(tr("Korean (ko)"), u"ko"_s);

    row = 0;
    inputLayout->addWidget(new QLabel(tr("Preferable area") + u":"_s, this), row, 0);
    inputLayout->addWidget(m_areas, row++, 1);
    inputLayout->addWidget(new QLabel(tr("Text language") + u":"_s, this), row, 0);
    inputLayout->addWidget(m_textLanguage, row++, 1);
    inputLayout->addWidget(m_editedMaster, row++, 0, 1, 2);
    inputLayout->setColumnStretch(1, 1);

    // 3. Tagging (XML Metabase)
    auto* taggingGroup  = new QGroupBox(tr("Tagging (XML Metabase)"), this);
    auto* taggingLayout = new QVBoxLayout(taggingGroup);

    auto* noteLabel = new QLabel(
        tr("Area selection, text language, and Edited Master durations apply on the next library scan/reload. Tag and "
           "cover edits are stored in external XML files without modifying the .iso, but fooyin requires the .iso file "
           "to be writable to allow tag or cover writes."),
        this);
    noteLabel->setWordWrap(true);

    taggingLayout->addWidget(m_editableTags);
    taggingLayout->addWidget(m_storeTagsWithIso);
    taggingLayout->addWidget(m_linkedTags);
    taggingLayout->addWidget(noteLabel);

    QObject::connect(m_editableTags, &QCheckBox::toggled, this, &SacdIsoSettingsDialog::updateTaggingControls);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(outputGroup);
    layout->addWidget(inputGroup);
    layout->addWidget(taggingGroup);
    layout->addWidget(buttons);

    m_rate->setCurrentIndex(std::max(0, m_rate->findData(sacdPcmRate())));
    m_outputFormat->setCurrentIndex(std::max(0, m_outputFormat->findData(sacdOutputFloat64())));
    m_lpf->setCurrentIndex(std::max(0, m_lpf->findData(sacdUltrasonicLpfHz())));
    m_gain->setValue(sacdGainDb());
    m_gainWithRg->setChecked(sacdGainWithRg());
    m_lfe->setCurrentIndex(std::max(0, m_lfe->findData(sacdLfeDb())));
    m_logOverloads->setChecked(sacdLogOverloads());
    m_areas->setCurrentIndex(std::max(0, m_areas->findData(static_cast<int>(areaSelection()))));
    const QString textLang = sacdTextLanguage();
    int textLangIndex      = m_textLanguage->findData(textLang);
    if(textLangIndex < 0 && !textLang.isEmpty()) {
        m_textLanguage->addItem(textLang, textLang);
        textLangIndex = m_textLanguage->count() - 1;
    }
    m_textLanguage->setCurrentIndex(std::max(0, textLangIndex));
    m_editedMaster->setChecked(sacdEditedMaster());
    m_editableTags->setChecked(sacdEditableTags());
    m_storeTagsWithIso->setChecked(sacdStoreTagsWithIso());
    m_linkedTags->setChecked(sacdLinkedTags());
    updateTaggingControls();
}

void SacdIsoSettingsDialog::restoreDefaults()
{
    m_rate->setCurrentIndex(std::max(0, m_rate->findData(DefaultSacdPcmRate)));
    m_outputFormat->setCurrentIndex(std::max(0, m_outputFormat->findData(false)));
    m_lpf->setCurrentIndex(std::max(0, m_lpf->findData(DefaultSacdUltrasonicLpf)));
    m_gain->setValue(0.0);
    m_gainWithRg->setChecked(false);
    m_lfe->setCurrentIndex(std::max(0, m_lfe->findData(0.0)));
    m_logOverloads->setChecked(false);
    m_areas->setCurrentIndex(std::max(0, m_areas->findData(static_cast<int>(AreaSelection::Both))));
    m_textLanguage->setCurrentIndex(std::max(0, m_textLanguage->findData(u""_s)));
    m_editedMaster->setChecked(false);
    m_editableTags->setChecked(true);
    m_storeTagsWithIso->setChecked(false);
    m_linkedTags->setChecked(true);
    updateTaggingControls();
}

void SacdIsoSettingsDialog::updateTaggingControls()
{
    const bool enabled = m_editableTags->isChecked();
    m_storeTagsWithIso->setEnabled(enabled);
    m_linkedTags->setEnabled(enabled);
}

void SacdIsoSettingsDialog::accept()
{
    m_settings.setValue(QLatin1String{SettingSacdPcmRate}, m_rate->currentData().toInt());
    m_settings.setValue(QLatin1String{SettingSacdFloat64}, m_outputFormat->currentData().toBool());
    m_settings.setValue(QLatin1String{SettingSacdUltrasonicLpf}, m_lpf->currentData().toInt());
    m_settings.setValue(QLatin1String{SettingSacdGainDb}, m_gain->value());
    m_settings.setValue(QLatin1String{SettingSacdGainWithRg}, m_gainWithRg->isChecked());
    m_settings.setValue(QLatin1String{SettingSacdLfeDb}, m_lfe->currentData().toDouble());
    m_settings.setValue(QLatin1String{SettingSacdLogOverloads}, m_logOverloads->isChecked());
    m_settings.setValue(QLatin1String{SettingAreaSelection}, m_areas->currentData().toInt());
    m_settings.setValue(QLatin1String{SettingSacdTextLanguage}, m_textLanguage->currentData().toString());
    m_settings.setValue(QLatin1String{SettingSacdEditedMaster}, m_editedMaster->isChecked());
    m_settings.setValue(QLatin1String{SettingEditableTags}, m_editableTags->isChecked());
    m_settings.setValue(QLatin1String{SettingStoreTagsWithIso}, m_storeTagsWithIso->isChecked());
    m_settings.setValue(QLatin1String{SettingLinkedTags}, m_linkedTags->isChecked());

    done(Accepted);
}
} // namespace Fooyin::SacdIso
