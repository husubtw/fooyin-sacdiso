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

#pragma once

#include <core/coresettings.h>

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace Fooyin::SacdIso {
class SacdIsoSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SacdIsoSettingsDialog(QWidget* parent = nullptr);

    void accept() override;

private:
    void restoreDefaults();
    void updateTaggingControls();

    FySettings m_settings;
    QComboBox* m_rate;
    QComboBox* m_outputFormat;
    QComboBox* m_lpf;
    QDoubleSpinBox* m_gain;
    QCheckBox* m_gainWithRg;
    QComboBox* m_lfe;
    QCheckBox* m_logOverloads;
    QComboBox* m_areas;
    QComboBox* m_textLanguage;
    QCheckBox* m_editedMaster;
    QCheckBox* m_editableTags;
    QCheckBox* m_storeTagsWithIso;
    QCheckBox* m_linkedTags;
};
} // namespace Fooyin::SacdIso
