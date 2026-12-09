///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2014 John Greb <karikoa@One.greyskull>                          //
// Copyright (C) 2015, 2017-2023 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2018 beta-tester <alpha-beta-release@gmx.net>                   //
// Copyright (C) 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
// Copyright (C) 2023 Arne Jünemann <das-iro@das-iro.de>                         //
// Copyright (C) 2023 Daniele Forsi <iu5hkx@gmail.com>                           //
//                                                                               //
// OpenGL interface modernization.                                               //
// See: http://doc.qt.io/qt-5/qopenglshaderprogram.html                          //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

#include <QLineEdit>
#include <QToolTip>
#include <QFileDialog>
#include <QMessageBox>
#include <QScreen>

#include "gui/glspectrumgui.h"
#include "dsp/fftwindow.h"
#include "dsp/spectrumvis.h"
#include "gui/glspectrum.h"
#include "gui/glspectrumview.h"
#include "gui/crightclickenabler.h"
#include "gui/wsspectrumsettingsdialog.h"
#include "gui/spectrummarkersdialog.h"
#include "gui/spectrumcalibrationpointsdialog.h"
#include "gui/spectrummeasurementsdialog.h"
#include "gui/spectrummeasurements.h"
#include "gui/flowlayout.h"
#include "gui/dialogpositioner.h"
#include "gui/dialpopup.h"
#include "util/colormap.h"
#include "util/db.h"
#include "ui_glspectrumgui.h"
#include "mainwindow.h"

#include <QMouseEvent>
#include <cmath>
#include <QHeaderView>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QCheckBox>
#include <QApplication>
#include "channel/channelgui.h"
#include <QPointer>
#include <QFile>
#include <QTextStream>
#include <QStandardPaths>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QTimer>


static inline double clamp01(double v) {
	if (v < 0.0) return 0.0;
	if (v > 1.0) return 1.0;
	return v;
}

const int GLSpectrumGUI::m_fpsMs[] = { 500, 200, 100, 50, 20, 10, 5, 2 };

GLSpectrumGUI::GLSpectrumGUI(QWidget* parent) :
	QWidget(parent),
	ui(new Ui::GLSpectrumGUI),
	m_spectrumVis(nullptr),
	m_glSpectrum(nullptr),
	m_doApplySettings(true),
	m_calibrationShiftdB(0.0),
	m_markersDialog(nullptr),
	m_networkManager(nullptr),
	m_apiTimer(nullptr),
	m_activeChannelGUI(nullptr)
{
	ui->setupUi(this);

	qApp->installEventFilter(this);

	// Use the custom flow layout for the 3 main horizontal layouts (lines)
	// The DF panel must stay below the plugin-button flow layout.  Remove it
	// before rebuilding the flow so it is not left above the plugin buttons.
	ui->verticalLayout->removeWidget(ui->dfDevicePanel);

	ui->verticalLayout->removeItem(ui->Line7Layout);
	ui->verticalLayout->removeItem(ui->Line6Layout);
	ui->verticalLayout->removeItem(ui->Line5Layout);
	ui->verticalLayout->removeItem(ui->Line4Layout);
	ui->verticalLayout->removeItem(ui->Line3Layout);
	ui->verticalLayout->removeItem(ui->Line2Layout);
	ui->verticalLayout->removeItem(ui->Line1Layout);
	FlowLayout* flowLayout = new FlowLayout(nullptr, 1, 1, 1);
	flowLayout->addItem(ui->Line1Layout);
	flowLayout->addItem(ui->Line2Layout);
	flowLayout->addItem(ui->Line3Layout);
	flowLayout->addItem(ui->Line4Layout);
	flowLayout->addItem(ui->Line5Layout);
	flowLayout->addItem(ui->Line6Layout);
	flowLayout->addItem(ui->Line7Layout);
	ui->verticalLayout->addItem(flowLayout);
	ui->verticalLayout->addWidget(ui->dfDevicePanel);

	on_linscale_toggled(false);
	//displayMeasurementGUI();

	QString levelStyle = QString(
		"QSpinBox {background-color: rgb(79, 79, 79);}"
		"QLineEdit {color: white; background-color: rgb(79, 79, 79); border: 1px solid gray; border-radius: 4px;}"
		"QTooltip {color: white; background-color: black;}"
	);
	ui->refLevel->setStyleSheet(levelStyle);
	ui->levelRange->setStyleSheet(levelStyle);
	ui->fftOverlap->setStyleSheet(levelStyle);
	ui->decayDivisor->setStyleSheet(levelStyle);

	ui->colorMap->addItems(ColorMap::getColorMapNames());
	ui->colorMap->setCurrentText("Angel");

	connect(&m_messageQueue, SIGNAL(messageEnqueued()), this, SLOT(handleInputMessages()));

	CRightClickEnabler* wsSpectrumRightClickEnabler = new CRightClickEnabler(ui->wsSpectrum);
	connect(wsSpectrumRightClickEnabler, SIGNAL(rightClick(const QPoint&)), this, SLOT(openWebsocketSpectrumSettingsDialog(const QPoint&)));

	CRightClickEnabler* calibrationPointsRightClickEnabler = new CRightClickEnabler(ui->calibration);
	connect(calibrationPointsRightClickEnabler, SIGNAL(rightClick(const QPoint&)), this, SLOT(openCalibrationPointsDialog(const QPoint&)));

	DialPopup::addPopupsToChildDials(this);

	connect(ui->adsb, SIGNAL(clicked()), this, SLOT(open_adsb()));
	connect(ui->am, SIGNAL(clicked()), this, SLOT(open_am()));
	connect(ui->ssb, SIGNAL(clicked()), this, SLOT(open_ssb()));
	connect(ui->wfm, SIGNAL(clicked()), this, SLOT(open_wfm()));
	connect(ui->btnAis, SIGNAL(clicked()), this, SLOT(open_ais()));
	connect(ui->btnNfm, SIGNAL(clicked()), this, SLOT(open_nfm()));
	connect(ui->btnDrf, SIGNAL(clicked()), this, SLOT(open_rdf()));
	connect(ui->iqRecord, SIGNAL(clicked()), this, SLOT(openIqRecord()));
	connect(ui->iqReplay, SIGNAL(clicked()), this, SLOT(openIqReplay()));
	connect(ui->frequencyScanner, SIGNAL(clicked()), this, SLOT(openFrequencyScanner()));
	connect(ui->widebandScanner, SIGNAL(clicked()), this, SLOT(openWidebandScanner()));
	connect(ui->btnCW, SIGNAL(clicked()), this, SLOT(openCW()));
	connect(ui->DFButton, &QPushButton::clicked, this, &GLSpectrumGUI::on_DF);

	ui->btnDrf->hide();

	// Compact DF/device control panel styling.
	ui->dfDevicePanel->setStyleSheet(
		"QGroupBox {"
		"  border: 1px solid rgb(82,82,82);"
		"  border-radius: 5px;"
		"  margin-top: 7px;"
		"  padding: 2px 4px 3px 4px;"
		"  color: rgb(220,220,220);"
		"  font-weight: bold;"
		"}"
		"QGroupBox::title {"
		"  subcontrol-origin: margin;"
		"  left: 8px;"
		"  padding: 0px 4px;"
		"}"
		"QLabel#connStatusLabel, QLabel#daqStatusLabel {"
		"  background: rgb(58,58,58);"
		"  border: 1px solid rgb(79,79,79);"
		"  border-radius: 4px;"
		"  padding: 1px 5px;"
		"}"
		"QLabel#dfActiveChannelLabel {"
		"  background: rgb(52,52,52);"
		"  border: 1px solid rgb(79,79,79);"
		"  border-radius: 4px;"
		"  padding: 1px 7px;"
		"  color: rgb(225,225,225);"
		"  font-size: 9pt;"
		"}"
		"QLabel#freqFromDF {"
		"  background: rgb(45,45,45);"
		"  border: 1px solid rgb(79,79,79);"
		"  border-radius: 4px;"
		"  padding: 1px 8px;"
		"  color: rgb(245,245,245);"
		"  font-family: 'Liberation Mono';"
		"  font-size: 9pt;"
		"}"
	);

	ui->connStatusLabel->setText("<span style='color:#cc0000; font-size:16pt;'>&#9679;</span>");
	ui->daqStatusLabel->setText("<span style='color:#cc0000; font-size:16pt;'>&#9679;</span>");
	ui->dfActiveChannelLabel->setText("Active: --");

	m_networkManager = new QNetworkAccessManager(this);
	m_networkManager->setProxy(QNetworkProxy::NoProxy);

	m_apiTimer = new QTimer(this);
	connect(m_apiTimer, &QTimer::timeout, this, &GLSpectrumGUI::fetchCenterFreq);
	connect(m_apiTimer, &QTimer::timeout, this, &GLSpectrumGUI::fetchDaqStatus);
	m_apiTimer->start(2000);

	ui->widebandScanner->setVisible(false);

	displaySettings();
	setAveragingCombo();

	// marker
	m_histMarkersTable = new SpectrumMeasurementsTable();
	m_histMarkersTable->setObjectName("histMarkersTable");
	m_histMarkersTable->setRowCount(1);
	m_histMarkersTable->setColumnCount(1);
	m_histMarkersTable->setShowGrid(true);
	m_histMarkersTable->setAlternatingRowColors(true);
	m_histMarkersTable->verticalHeader()->setVisible(false);
	m_histMarkersTable->horizontalHeader()->setStretchLastSection(true);
	m_histMarkersTable->horizontalHeader()->setSectionsMovable(true);

	m_histMarkersTable->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	m_histMarkersTable->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);

	ui->verticalLayout->addWidget(m_histMarkersTable);
	m_histMarkersTable->setVisible(false);

	// === NEW: Waterfall markers table ===
	m_waterfallMarkersTable = new SpectrumMeasurementsTable();
	m_waterfallMarkersTable->setObjectName("waterfallMarkersTable");
	m_waterfallMarkersTable->setRowCount(1);
	m_waterfallMarkersTable->setColumnCount(1);
	m_waterfallMarkersTable->setShowGrid(true);
	m_waterfallMarkersTable->setAlternatingRowColors(true);
	m_waterfallMarkersTable->verticalHeader()->setVisible(false);
	m_waterfallMarkersTable->horizontalHeader()->setStretchLastSection(true);
	m_waterfallMarkersTable->horizontalHeader()->setSectionsMovable(true);

	m_waterfallMarkersTable->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	m_waterfallMarkersTable->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);

	ui->verticalLayout->addWidget(m_waterfallMarkersTable);
	m_waterfallMarkersTable->setVisible(false);

	rebuildHistogramMarkersTable();
	rebuildWaterfallMarkersTable();
}

GLSpectrumGUI::~GLSpectrumGUI()
{
	qApp->removeEventFilter(this);

	if (m_markersDialog) {
		delete m_markersDialog;
	}

	if (m_apiTimer) {
		m_apiTimer->stop();
		m_apiTimer->disconnect();
	}

	if (m_networkManager) {
		m_networkManager->disconnect();
		m_networkManager->deleteLater();
		m_networkManager = nullptr;
	}

	delete ui;
}

void GLSpectrumGUI::setBuddies(SpectrumVis* spectrumVis, GLSpectrum* glSpectrum)
{
	m_spectrumVis = spectrumVis;
	m_glSpectrum = glSpectrum;
	m_glSpectrum->setSpectrumVis(spectrumVis);
	m_glSpectrum->setMessageQueueToGUI(&m_messageQueue);
	m_spectrumVis->setMessageQueueToGUI(&m_messageQueue);

	// marker 
	rebuildHistogramMarkersTable();
	rebuildWaterfallMarkersTable();

	applySettings();

	// marker
	

	//m_glSpectrum->setManualSpan(100000000LL, 90000000, 90000000); // ±30 MHz di sekitar 100 MHz
	//m_glSpectrum->setCenterFrequency(100000000LL);                // geser center ke 101 MHz
	//m_glSpectrum->setManualSpan(100000000LL, 90000000, 90000000); // asimetris 10/50 MHz
}

void GLSpectrumGUI::resetToDefaults()
{
	m_settings.resetToDefaults();
	displaySettings();
	applySettings();
}

QByteArray GLSpectrumGUI::serialize() const
{
	const_cast<GLSpectrumGUI*>(this)->m_settings.getHistogramMarkers() = m_glSpectrum->getHistogramMarkers();
	const_cast<GLSpectrumGUI*>(this)->m_settings.getWaterfallMarkers() = m_glSpectrum->getWaterfallMarkers();
	return m_settings.serialize();
}

bool GLSpectrumGUI::deserialize(const QByteArray& data)
{
	if (m_settings.deserialize(data))
	{
		m_glSpectrum->setHistogramMarkers(m_settings.getHistogramMarkers());
		m_glSpectrum->setWaterfallMarkers(m_settings.getWaterfallMarkers());
		setAveragingCombo();
		displaySettings(); // ends with blockApplySettings(false)
		applySettings();

		// marker
		rebuildHistogramMarkersTable();
		rebuildWaterfallMarkersTable();

		return true;
	}
	else
	{
		resetToDefaults();
		return false;
	}
}

void GLSpectrumGUI::formatTo(SWGSDRangel::SWGObject* swgObject) const
{
	m_settings.formatTo(swgObject);
}

void GLSpectrumGUI::updateFrom(const QStringList& keys, const SWGSDRangel::SWGObject* swgObject)
{
	m_settings.updateFrom(keys, swgObject);
}

void GLSpectrumGUI::updateSettings()
{
	displaySettings();
	applySettings();
}

void GLSpectrumGUI::displaySettings()
{
	blockApplySettings(true);
	ui->showAllControls->setChecked(m_settings.m_showAllControls);
	ui->refLevel->setValue(m_settings.m_refLevel + m_calibrationShiftdB);
	ui->levelRange->setValue(m_settings.m_powerRange);
	ui->decay->setSliderPosition(m_settings.m_decay);
	ui->decayDivisor->setValue(m_settings.m_decayDivisor);
	ui->stroke->setSliderPosition(m_settings.m_histogramStroke);
	ui->waterfall->setChecked(m_settings.m_displayWaterfall);
	ui->spectrogram->setChecked(m_settings.m_display3DSpectrogram);
	ui->spectrogramStyle->setCurrentIndex((int)m_settings.m_3DSpectrogramStyle);
	ui->spectrogramStyle->setVisible(m_settings.m_display3DSpectrogram && m_settings.m_showAllControls);
	ui->colorMap->setCurrentText(m_settings.m_colorMap);
	ui->currentLine->blockSignals(true);
	ui->currentFill->blockSignals(true);
	ui->currentGradient->blockSignals(true);
	ui->currentLine->setChecked(m_settings.m_displayCurrent && (m_settings.m_spectrumStyle == SpectrumSettings::SpectrumStyle::Line));
	ui->currentFill->setChecked(m_settings.m_displayCurrent && (m_settings.m_spectrumStyle == SpectrumSettings::SpectrumStyle::Fill));
	ui->currentGradient->setChecked(m_settings.m_displayCurrent && (m_settings.m_spectrumStyle == SpectrumSettings::SpectrumStyle::Gradient));
	ui->currentLine->blockSignals(false);
	ui->currentFill->blockSignals(false);
	ui->currentGradient->blockSignals(false);
	ui->maxHold->setChecked(m_settings.m_displayMaxHold);
	ui->histogram->setChecked(m_settings.m_displayHistogram);

	m_settings.m_invertedWaterfall = true;
	ui->invertWaterfall->setChecked(m_settings.m_invertedWaterfall);
	ui->grid->setChecked(m_settings.m_displayGrid);
	ui->gridIntensity->setSliderPosition(m_settings.m_displayGridIntensity);
	ui->truncateScale->setChecked(m_settings.m_truncateFreqScale);

	ui->decay->setToolTip(QString("Decay: %1").arg(m_settings.m_decay));
	ui->decayDivisor->setToolTip(QString("Decay divisor: %1").arg(m_settings.m_decayDivisor));
	ui->stroke->setToolTip(QString("Stroke: %1").arg(m_settings.m_histogramStroke));
	ui->gridIntensity->setToolTip(QString("Grid intensity: %1").arg(m_settings.m_displayGridIntensity));
	ui->traceIntensity->setToolTip(QString("Trace intensity: %1").arg(m_settings.m_displayTraceIntensity));

	ui->fftWindow->blockSignals(true);
	ui->averaging->blockSignals(true);
	ui->averagingMode->blockSignals(true);
	ui->linscale->blockSignals(true);

	ui->fftWindow->setCurrentIndex(m_settings.m_fftWindow);

	for (int i = SpectrumSettings::m_log2FFTSizeMin; i <= SpectrumSettings::m_log2FFTSizeMax; i++)
	{
		if (m_settings.m_fftSize == (1 << i))
		{
			ui->fftSize->setCurrentIndex(i - SpectrumSettings::m_log2FFTSizeMin);
			break;
		}
	}

	setFFTSizeToolitp();
	unsigned int i = 0;

	for (; i < sizeof(m_fpsMs) / sizeof(m_fpsMs[0]); i++)
	{
		if (m_settings.m_fpsPeriodMs >= m_fpsMs[i]) {
			break;
		}
	}

	ui->fps->setCurrentIndex(i);

	ui->fftOverlap->setValue(m_settings.m_fftOverlap);
	setMaximumOverlap();
	ui->averaging->setCurrentIndex(m_settings.m_averagingIndex);
	ui->averagingMode->setCurrentIndex((int)m_settings.m_averagingMode);
	ui->linscale->setChecked(m_settings.m_linear);
	setAveragingToolitp();
	ui->calibration->setChecked(m_settings.m_useCalibration);
	ui->resetMeasurements->setVisible(m_settings.m_measurement >= SpectrumSettings::MeasurementChannelPower);
	displayGotoMarkers();
	displayControls();

	ui->fftWindow->blockSignals(false);
	ui->averaging->blockSignals(false);
	ui->averagingMode->blockSignals(false);
	ui->linscale->blockSignals(false);
	blockApplySettings(false);

	updateMeasurements();

	ui->invertWaterfall->hide();
	ui->grid->hide();
	ui->gridIntensity->hide();
	ui->truncateScale->hide();
	ui->clearSpectrum->hide();
	ui->decay->hide();
	ui->currentLine->hide();
	ui->currentFill->hide();
	ui->currentGradient->hide();
	ui->traceIntensity->hide();
	ui->colorMap->hide();
	ui->spectrogramStyle->hide();
	ui->fftWindow->hide();
	ui->fftOverlap->hide();
	ui->linscale->hide();
	//ui->freeze->hide();
	//ui->save->hide();
	ui->wsSpectrum->hide();
	//ui->markers->hide();
	ui->calibration->hide();
	//ui->gotoMarker->hide();
	ui->stroke->hide();
	//ui->btnCW->hide();
	ui->btnAis->hide();
	ui->btnNfm->hide();
}

void GLSpectrumGUI::displayControls()
{
	ui->grid->setVisible(m_settings.m_showAllControls);
	ui->gridIntensity->setVisible(m_settings.m_showAllControls);
	ui->truncateScale->setVisible(m_settings.m_showAllControls);
	ui->clearSpectrum->setVisible(m_settings.m_showAllControls);
	ui->histogram->setVisible(m_settings.m_showAllControls);
	ui->maxHold->setVisible(m_settings.m_showAllControls);
	ui->decay->setVisible(m_settings.m_showAllControls);
	ui->decayDivisor->setVisible(m_settings.m_showAllControls);
	ui->stroke->setVisible(m_settings.m_showAllControls);
	ui->currentLine->setVisible(m_settings.m_showAllControls);
	ui->currentFill->setVisible(m_settings.m_showAllControls);
	ui->currentGradient->setVisible(m_settings.m_showAllControls);
	ui->traceIntensity->setVisible(m_settings.m_showAllControls);
	ui->colorMap->setVisible(m_settings.m_showAllControls);
	ui->invertWaterfall->setVisible(m_settings.m_showAllControls);
	ui->waterfall->setVisible(m_settings.m_showAllControls);
	ui->spectrogram->setVisible(m_settings.m_showAllControls);
	ui->spectrogramStyle->setVisible(m_settings.m_showAllControls);
	ui->fftWindow->setVisible(m_settings.m_showAllControls);
	ui->fftSize->setVisible(m_settings.m_showAllControls);
	ui->fftOverlap->setVisible(m_settings.m_showAllControls);
	ui->fps->setVisible(m_settings.m_showAllControls);
	ui->linscale->setVisible(m_settings.m_showAllControls);
	ui->save->setVisible(m_settings.m_showAllControls);
	ui->wsSpectrum->setVisible(m_settings.m_showAllControls);
	ui->calibration->setVisible(m_settings.m_showAllControls);
	ui->markers->setVisible(m_settings.m_showAllControls);
}

void GLSpectrumGUI::displayGotoMarkers()
{
	ui->gotoMarker->clear();
	ui->gotoMarker->addItem("Go to...");

	for (auto marker : m_settings.m_annoationMarkers)
	{
		if (marker.m_show != SpectrumAnnotationMarker::Hidden)
		{
			qint64 freq = marker.m_startFrequency + marker.m_bandwidth / 2;
			QString freqString = displayScaled(freq, 'f', 3, true);
			ui->gotoMarker->addItem(QString("%1 - %2").arg(marker.m_text).arg(freqString));
		}
	}

	ui->gotoMarker->setVisible(m_glSpectrum && m_glSpectrum->isDeviceSpectrum() && (ui->gotoMarker->count() > 1));
}

QString GLSpectrumGUI::displayScaled(int64_t value, char type, int precision, bool showMult)
{
	int64_t posValue = (value < 0) ? -value : value;

	if (posValue < 1000) {
		return tr("%1").arg(QString::number(value, type, precision));
	}
	else if (posValue < 1000000) {
		return tr("%1%2").arg(QString::number(value / 1000.0, type, precision)).arg(showMult ? "k" : "");
	}
	else if (posValue < 1000000000) {
		return tr("%1%2").arg(QString::number(value / 1000000.0, type, precision)).arg(showMult ? "M" : "");
	}
	else if (posValue < 1000000000000) {
		return tr("%1%2").arg(QString::number(value / 1000000000.0, type, precision)).arg(showMult ? "G" : "");
	}
	else {
		return tr("%1").arg(QString::number(value, 'e', precision));
	}
}

void GLSpectrumGUI::blockApplySettings(bool block)
{
	m_doApplySettings = !block;
}

void GLSpectrumGUI::applySettings()
{
	if (!m_doApplySettings) {
		return;
	}

	if (m_spectrumVis)
	{
		SpectrumVis::MsgConfigureSpectrumVis* msg = SpectrumVis::MsgConfigureSpectrumVis::create(m_settings, false);
		m_spectrumVis->getInputMessageQueue()->push(msg);
	}
}

void GLSpectrumGUI::applySpectrumSettings()
{
	m_glSpectrum->setDisplayWaterfall(m_settings.m_displayWaterfall);
	m_glSpectrum->setDisplay3DSpectrogram(m_settings.m_display3DSpectrogram);
	m_glSpectrum->set3DSpectrogramStyle(m_settings.m_3DSpectrogramStyle);
	m_glSpectrum->setColorMapName(m_settings.m_colorMap);
	m_glSpectrum->setSpectrumStyle(m_settings.m_spectrumStyle);
	m_glSpectrum->setInvertedWaterfall(m_settings.m_invertedWaterfall);
	m_glSpectrum->setDisplayMaxHold(m_settings.m_displayMaxHold);
	m_glSpectrum->setDisplayCurrent(m_settings.m_displayCurrent);
	m_glSpectrum->setDisplayHistogram(m_settings.m_displayHistogram);
	m_glSpectrum->setDecay(m_settings.m_decay);
	m_glSpectrum->setDecayDivisor(m_settings.m_decayDivisor);
	m_glSpectrum->setHistoStroke(m_settings.m_histogramStroke);
	m_glSpectrum->setDisplayGrid(m_settings.m_displayGrid);
	m_glSpectrum->setDisplayGridIntensity(m_settings.m_displayGridIntensity);
	m_glSpectrum->setDisplayTraceIntensity(m_settings.m_displayTraceIntensity);
	m_glSpectrum->setWaterfallShare(m_settings.m_waterfallShare);

	if ((m_settings.m_averagingMode == SpectrumSettings::AvgModeFixed) || (m_settings.m_averagingMode == SpectrumSettings::AvgModeMax)) {
		m_glSpectrum->setTimingRate(SpectrumSettings::getAveragingValue(m_settings.m_averagingIndex, m_settings.m_averagingMode) == 0 ?
			1 :
			SpectrumSettings::getAveragingValue(m_settings.m_averagingIndex, m_settings.m_averagingMode));
	}
	else {
		m_glSpectrum->setTimingRate(1);
	}

	Real refLevel = m_settings.m_linear ? pow(10.0, m_settings.m_refLevel / 10.0) : m_settings.m_refLevel;
	Real powerRange = m_settings.m_linear ? pow(10.0, m_settings.m_refLevel / 10.0) : m_settings.m_powerRange;
	qDebug("GLSpectrumGUI::applySpectrumSettings: refLevel: %e powerRange: %e", refLevel, powerRange);
	m_glSpectrum->setReferenceLevel(refLevel);
	m_glSpectrum->setPowerRange(powerRange);
	m_glSpectrum->setFPSPeriodMs(m_settings.m_fpsPeriodMs);
	m_glSpectrum->setFreqScaleTruncationMode(m_settings.m_truncateFreqScale);
	m_glSpectrum->setLinear(m_settings.m_linear);
	m_glSpectrum->setUseCalibration(m_settings.m_useCalibration);

	m_glSpectrum->setHistogramMarkers(m_settings.m_histogramMarkers);
	m_glSpectrum->setWaterfallMarkers(m_settings.m_waterfallMarkers);
	m_glSpectrum->setAnnotationMarkers(m_settings.m_annoationMarkers);
	m_glSpectrum->setMarkersDisplay(m_settings.m_markersDisplay);
	m_glSpectrum->setCalibrationPoints(m_settings.m_calibrationPoints);
	m_glSpectrum->setCalibrationInterpMode(m_settings.m_calibrationInterpMode);

	// marker
	rebuildHistogramMarkersTable();
	rebuildWaterfallMarkersTable();

}

void GLSpectrumGUI::on_fftWindow_currentIndexChanged(int index)
{
	m_settings.m_fftWindow = (FFTWindow::Function)index;
	applySettings();
}

void GLSpectrumGUI::on_fftSize_currentIndexChanged(int index)
{
	m_settings.m_fftSize = 1 << (SpectrumSettings::m_log2FFTSizeMin + index);
	setAveragingCombo();
	setMaximumOverlap();
	applySettings();
	setAveragingToolitp();
	setFFTSizeToolitp();
}

void GLSpectrumGUI::on_fftOverlap_valueChanged(int value)
{
	m_settings.m_fftOverlap = value;
	setMaximumOverlap();
	applySettings();
	setAveragingToolitp();
}

void GLSpectrumGUI::on_autoscale_clicked(bool checked)
{
	(void)checked;

	if (!m_spectrumVis) {
		return;
	}

	std::vector<Real> psd;
	m_spectrumVis->getZoomedPSDCopy(psd);
	int avgRange = m_settings.m_fftSize / 32;

	if (psd.size() < (unsigned int)avgRange) {
		return;
	}

	std::sort(psd.begin(), psd.end());
	float max = psd[psd.size() - 1];
	float minSum = 0.0f;

	for (int i = 0; i < avgRange; i++) {
		minSum += psd[i];
	}

	float minAvg = minSum / avgRange;
	int minLvl = CalcDb::dbPower(minAvg * 2);
	int maxLvl = CalcDb::dbPower(max * 10);

	m_settings.m_refLevel = maxLvl;
	m_settings.m_powerRange = maxLvl - minLvl;
	ui->refLevel->setValue(m_settings.m_refLevel + m_calibrationShiftdB);
	ui->levelRange->setValue(m_settings.m_powerRange);
	// qDebug("GLSpectrumGUI::on_autoscale_clicked: max: %d min %d max: %e min: %e",
	//     maxLvl, minLvl, maxAvg, minAvg);

	applySettings();
}

void GLSpectrumGUI::on_averagingMode_currentIndexChanged(int index)
{
	m_settings.m_averagingMode = index < 0 ?
		SpectrumSettings::AvgModeNone :
		index > 3 ?
		SpectrumSettings::AvgModeMax :
		(SpectrumSettings::AveragingMode)index;

	setAveragingCombo();
	applySettings();
	setAveragingToolitp();
}

void GLSpectrumGUI::on_averaging_currentIndexChanged(int index)
{
	m_settings.m_averagingIndex = index;
	applySettings();
	setAveragingToolitp();
}

void GLSpectrumGUI::on_linscale_toggled(bool checked)
{
	m_settings.m_linear = checked;
	applySettings();
}

void GLSpectrumGUI::on_wsSpectrum_toggled(bool checked)
{
	if (m_spectrumVis)
	{
		SpectrumVis::MsgConfigureWSpectrumOpenClose* msg = SpectrumVis::MsgConfigureWSpectrumOpenClose::create(checked);
		m_spectrumVis->getInputMessageQueue()->push(msg);
	}
}

void GLSpectrumGUI::on_markers_clicked(bool checked)
{
	(void)checked;

	/*if (!m_glSpectrum || m_markersDialog) {
		return;
	}*/

	if (!m_glSpectrum) {
		return;
	}

	m_markersDialog = new SpectrumMarkersDialog(
		m_glSpectrum->getHistogramMarkers(),
		m_glSpectrum->getWaterfallMarkers(),
		m_glSpectrum->getAnnotationMarkers(),
		m_glSpectrum->getMarkersDisplay(),
		m_glSpectrum->getHistogramFindPeaks(),
		m_calibrationShiftdB,
		this
	);

	m_markersDialog->setCenterFrequency(m_glSpectrum->getCenterFrequency());
	m_markersDialog->setPower(m_glSpectrum->getPowerMax() / 2.0f);
	m_markersDialog->setTime(m_glSpectrum->getTimeMax() / 2.0f);

	connect(m_markersDialog, SIGNAL(updateHistogram()), this, SLOT(updateHistogramMarkers()));
	connect(m_markersDialog, SIGNAL(updateWaterfall()), this, SLOT(updateWaterfallMarkers()));
	connect(m_markersDialog, SIGNAL(updateAnnotations()), this, SLOT(updateAnnotationMarkers()));
	connect(m_markersDialog, SIGNAL(updateMarkersDisplay()), this, SLOT(updateMarkersDisplay()));
	connect(m_markersDialog, SIGNAL(finished(int)), this, SLOT(closeMarkersDialog()));

	QPoint globalCursorPos = QCursor::pos();
	QScreen* screen = QGuiApplication::screenAt(globalCursorPos);
	QRect mouseScreenGeometry = screen->geometry();
	QPoint localCursorPos = globalCursorPos - mouseScreenGeometry.topLeft();
	m_markersDialog->move(localCursorPos);
	new DialogPositioner(m_markersDialog, false);

	// marker
	if (m_glSpectrum) {
		m_glSpectrum->installEventFilter(this);
		m_glSpectrum->setMouseTracking(true);
	}

	m_markersDialog->show();

	// marker
	connect(m_markersDialog, &SpectrumMarkersDialog::deltaModeChanged,
		this, [this](bool on) {
			if (!m_glSpectrum) return;
			m_glSpectrum->setHistogramDeltaMode(on);
			rebuildHistogramMarkersTable();
			rebuildWaterfallMarkersTable();
			refreshHistogramMarkersTableData();
		});

	connect(m_markersDialog, &SpectrumMarkersDialog::histogramReferenceIndexChanged,
		this, [this](int idx) {
			if (!m_glSpectrum) return;
			m_glSpectrum->setHistogramReferenceIndex(idx);
			refreshHistogramMarkersTableData();
		});

	connect(m_markersDialog, &SpectrumMarkersDialog::waterfallReferenceIndexChanged,
		this, [this](int idx) {
			if (!m_glSpectrum) return;
			m_glSpectrum->setWaterfallReferenceIndex(idx);
			refreshWaterfallMarkersTableData();
		});

	if (auto cb = m_markersDialog->findChild<QComboBox*>("HsetReference")) {
		int idx = m_glSpectrum ? m_glSpectrum->histogramReferenceIndex() : 0;
		cb->setCurrentIndex(idx);
	}

	if (auto cb = m_markersDialog->findChild<QComboBox*>("WWSetReference")) {
		int idx = m_glSpectrum ? m_glSpectrum->waterfallReferenceIndex() : 0;
		cb->setCurrentIndex(idx);
	}


	// Set state awal radio dari View
	if (auto cb = m_markersDialog->findChild<QCheckBox*>("deltaModeRadio")) {
		cb->setChecked(m_glSpectrum && m_glSpectrum->getHistogramDeltaMode());
	}

	// ==== Peak actions ====
	// Peak: minta peak tertinggi yg available (order=1; View akan menghindari peak yg sdg dipakai marker lain)
	connect(m_markersDialog, &SpectrumMarkersDialog::requestMarkerPeak, this,
		[this](int idx) {
		if (!m_glSpectrum) return;
			m_glSpectrum->setHistogramMarkerFollowPeak(idx, 1);
	});

	// Next Peak: minta peak berikutnya untuk marker tsb.
	// Hint: kita kirim order=0 sebagai "NEXT" (View akan membaca state dan maju 1 order).
	connect(m_markersDialog, &SpectrumMarkersDialog::requestMarkerNextPeak, this,
		[this](int idx) {
			if (!m_glSpectrum) return;
				m_glSpectrum->setHistogramMarkerFollowPeak(idx, 0);
	});

}

void GLSpectrumGUI::closeMarkersDialog()
{
	m_settings.m_histogramMarkers = m_glSpectrum->getHistogramMarkers();
	m_settings.m_waterfallMarkers = m_glSpectrum->getWaterfallMarkers();
	m_settings.m_annoationMarkers = m_glSpectrum->getAnnotationMarkers();
	m_settings.m_markersDisplay = m_glSpectrum->getMarkersDisplay();

	displayGotoMarkers();
	applySettings();

	

	//marker
	if (m_glSpectrum) {
		m_glSpectrum->removeEventFilter(this);
		m_glSpectrum->unsetCursor();
	}
	m_dragKind = DragKind::None;
	m_dragIndex = -1;

	delete m_markersDialog;
	m_markersDialog = nullptr;
}

// Save spectrum data to a CSV file
void GLSpectrumGUI::on_save_clicked(bool checked)
{
	(void)checked;

	// Get filename to write
	QFileDialog fileDialog(nullptr, "Select file to save data to", "", "*.csv");
	fileDialog.setAcceptMode(QFileDialog::AcceptSave);
	if (fileDialog.exec())
	{
		QStringList fileNames = fileDialog.selectedFiles();
		if (fileNames.size() > 0)
		{
			// Get spectrum data (This vector can be larger than fftSize)
			std::vector<Real> spectrum;
			m_spectrumVis->getPowerSpectrumCopy(spectrum);

			// Write to text file
			QFile file(fileNames[0]);
			if (file.open(QIODevice::WriteOnly))
			{
				QTextStream out(&file);
				float frequency = m_glSpectrum->getCenterFrequency() - (m_glSpectrum->getSampleRate() / 2.0f);
				float rbw = m_glSpectrum->getSampleRate() / (float)m_settings.m_fftSize;
				out << "\"Frequency\",\"Power\"\n";
				for (int i = 0; i < m_settings.m_fftSize; i++)
				{
					out << frequency << "," << spectrum[i] << "\n";
					frequency += rbw;
				}
				file.close();
			}
			else
			{
				QMessageBox::critical(this, "Spectrum", QString("Failed to open file %1").arg(fileNames[0]));
			}
		}
	}
}

void GLSpectrumGUI::on_refLevel_valueChanged(int value)
{
	m_settings.m_refLevel = value - m_calibrationShiftdB;
	applySettings();
}

void GLSpectrumGUI::on_levelRange_valueChanged(int value)
{
	m_settings.m_powerRange = value;
	applySettings();
}

void GLSpectrumGUI::on_fps_currentIndexChanged(int index)
{
	m_settings.m_fpsPeriodMs = m_fpsMs[index];
	applySettings();
}

void GLSpectrumGUI::on_decay_valueChanged(int index)
{
	m_settings.m_decay = index;
	ui->decay->setToolTip(QString("Decay: %1").arg(m_settings.m_decay));
	applySettings();
}

void GLSpectrumGUI::on_decayDivisor_valueChanged(int index)
{
	m_settings.m_decayDivisor = index;
	ui->decayDivisor->setToolTip(QString("Decay divisor: %1").arg(m_settings.m_decayDivisor));
	applySettings();
}

void GLSpectrumGUI::on_stroke_valueChanged(int index)
{
	m_settings.m_histogramStroke = index;
	ui->stroke->setToolTip(QString("Stroke: %1").arg(m_settings.m_histogramStroke));
	applySettings();
}

void GLSpectrumGUI::on_spectrogramStyle_currentIndexChanged(int index)
{
	m_settings.m_3DSpectrogramStyle = (SpectrumSettings::SpectrogramStyle)index;
	applySettings();
}

void GLSpectrumGUI::on_colorMap_currentIndexChanged(int index)
{
	(void)index;
	m_settings.m_colorMap = ui->colorMap->currentText();
	applySettings();
}

void GLSpectrumGUI::on_waterfall_toggled(bool checked)
{
	m_settings.m_displayWaterfall = checked;
	if (checked)
	{
		blockApplySettings(true);
		ui->spectrogram->setChecked(false);
		blockApplySettings(false);
	}
	applySettings();
}

void GLSpectrumGUI::on_spectrogram_toggled(bool checked)
{
	m_settings.m_display3DSpectrogram = checked;
	if (checked)
	{
		blockApplySettings(true);
		ui->waterfall->setChecked(false);
		blockApplySettings(false);
	}
	ui->spectrogramStyle->setVisible(m_settings.m_display3DSpectrogram && m_settings.m_showAllControls);
	applySettings();
}

void GLSpectrumGUI::on_histogram_toggled(bool checked)
{
	m_settings.m_displayHistogram = checked;
	applySettings();
}

void GLSpectrumGUI::on_maxHold_toggled(bool checked)
{
	m_settings.m_displayMaxHold = checked;
	applySettings();
}

void GLSpectrumGUI::on_currentLine_toggled(bool checked)
{
	ui->currentFill->blockSignals(true);
	ui->currentGradient->blockSignals(true);
	ui->currentFill->setChecked(false);
	ui->currentGradient->setChecked(false);
	ui->currentFill->blockSignals(false);
	ui->currentGradient->blockSignals(false);
	m_settings.m_spectrumStyle = SpectrumSettings::SpectrumStyle::Line;
	m_settings.m_displayCurrent = checked;
	applySettings();
}

void GLSpectrumGUI::on_currentFill_toggled(bool checked)
{
	ui->currentLine->blockSignals(true);
	ui->currentGradient->blockSignals(true);
	ui->currentLine->setChecked(false);
	ui->currentGradient->setChecked(false);
	ui->currentLine->blockSignals(false);
	ui->currentGradient->blockSignals(false);
	m_settings.m_spectrumStyle = SpectrumSettings::SpectrumStyle::Fill;
	m_settings.m_displayCurrent = checked;
	applySettings();
}

void GLSpectrumGUI::on_currentGradient_toggled(bool checked)
{
	ui->currentLine->blockSignals(true);
	ui->currentFill->blockSignals(true);
	ui->currentLine->setChecked(false);
	ui->currentFill->setChecked(false);
	ui->currentLine->blockSignals(false);
	ui->currentFill->blockSignals(false);
	m_settings.m_spectrumStyle = SpectrumSettings::SpectrumStyle::Gradient;
	m_settings.m_displayCurrent = checked;
	applySettings();
}

void GLSpectrumGUI::on_invertWaterfall_toggled(bool checked)
{
	m_settings.m_invertedWaterfall = checked;
	applySettings();
}

void GLSpectrumGUI::on_showAllControls_toggled(bool checked)
{
	m_settings.m_showAllControls = checked;
	displayControls();
	applySettings();
}

void GLSpectrumGUI::on_grid_toggled(bool checked)
{
	m_settings.m_displayGrid = checked;
	applySettings();
}

void GLSpectrumGUI::on_gridIntensity_valueChanged(int index)
{
	m_settings.m_displayGridIntensity = index;
	ui->gridIntensity->setToolTip(QString("Grid intensity: %1").arg(m_settings.m_displayGridIntensity));
	applySettings();
}

void GLSpectrumGUI::on_truncateScale_toggled(bool checked)
{
	m_settings.m_truncateFreqScale = checked;
	applySettings();
}

void GLSpectrumGUI::on_traceIntensity_valueChanged(int index)
{
	m_settings.m_displayTraceIntensity = index;
	ui->traceIntensity->setToolTip(QString("Trace intensity: %1").arg(m_settings.m_displayTraceIntensity));
	applySettings();
}

void GLSpectrumGUI::on_clearSpectrum_clicked(bool checked)
{
	(void)checked;

	if (m_glSpectrum) {
		m_glSpectrum->clearSpectrumHistogram();
	}
}

void GLSpectrumGUI::on_freeze_toggled(bool checked)
{
	SpectrumVis::MsgStartStop* msg = SpectrumVis::MsgStartStop::create(!checked);
	m_spectrumVis->getInputMessageQueue()->push(msg);
}

void GLSpectrumGUI::on_calibration_toggled(bool checked)
{
	m_settings.m_useCalibration = checked;
	applySettings();
}

void GLSpectrumGUI::on_DF()
{
    if (!m_glSpectrum || !m_networkManager) {
        qDebug() << "DF Clicked :: spectrum or network manager is not available";
        return;
    }

    // Current displayed/device frequency.
    const qint64 currentFreqHz = m_glSpectrum->getCenterFrequency();

    // ChannelGUI's ChannelMarker carries the same channel frequency offset
    // used by the demodulator settings (m_inputFrequencyOffset).
    qint64 inputFrequencyOffset = 0;
    QString activeChannelTitle = "None";

    if (m_activeChannelGUI) {
        inputFrequencyOffset = m_activeChannelGUI->getChannelMarker().getCenterFrequency();
        activeChannelTitle = m_activeChannelGUI->getTitle();
    }

    // The plugin input offset is relative to the current device/spectrum frequency.
    // Therefore the tuned plugin frequency is current frequency + input offset.
    const qint64 dfFreqHz = currentFreqHz + inputFrequencyOffset;
    const double dfFreqMHz = static_cast<double>(dfFreqHz) / 1000000.0;

    qDebug() << "DF Formula: Current Frequency + m_inputFrequencyOffset";
    qDebug() << "DF Clicked :: Current Frequency(Hz) =" << currentFreqHz;
    qDebug() << "DF Clicked :: Active Channel =" << activeChannelTitle;
    qDebug() << "DF Clicked :: m_inputFrequencyOffset(Hz) =" << inputFrequencyOffset;
    qDebug() << "DF Clicked :: DF Frequency(Hz) =" << dfFreqHz;
    qDebug() << "DF Clicked :: DF Frequency(MHz) =" << QString::number(dfFreqMHz, 'f', 6);

    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);

    QFile file(path + "/ip_device.txt");
    QString ip = "192.168.1.10";

    if (file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        QTextStream in(&file);
        const QString savedIp = in.readLine().trimmed();

        if (!savedIp.isEmpty()) {
            ip = savedIp;
        }

        file.close();
    }

    const QString urlString = QString("http://%1:8080/api/daq/center-freq").arg(ip);

    QNetworkRequest request{QUrl(urlString)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("accept", "*/*");

    QJsonObject json;
    json["daq_center_freq"] = dfFreqMHz;

    const QJsonDocument doc(json);
    const QByteArray data = doc.toJson(QJsonDocument::Compact);

    qDebug() << "POST Payload:" << data;

    QNetworkReply* reply = m_networkManager->post(request, data);

    if (!reply) {
        return;
    }

    connect(reply, &QNetworkReply::finished, this, [reply]() {
        const int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray response = reply->readAll();

        if (reply->error() != QNetworkReply::NoError) {
            qDebug() << "HTTP Status:" << statusCode;
            qDebug() << "API Error:" << reply->errorString();
            qDebug() << "API Body:" << response;
        }
        else {
            qDebug() << "HTTP Status:" << statusCode;
            qDebug() << "API Response:" << response;
        }

        reply->deleteLater();
    });
}

void GLSpectrumGUI::fetchCenterFreq()
{
    QPointer<GLSpectrumGUI> guard(this);

    if (!guard || !m_networkManager) {
        return;
    }

    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);

    QFile syncFile(path + "/kraken_sync.txt");
    bool isConnected = false;

    if (syncFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (syncFile.readLine().trimmed() == "1") {
            isConnected = true;
        }
        syncFile.close();
    }

    if (!isConnected) {
        if (ui && ui->freqFromDF) {
            ui->freqFromDF->setText("Device DF  -- MHz");
        }
        return;
    }

    QFile file(path + "/ip_device.txt");
    QString ip = "192.168.1.10";

    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString savedIp = file.readLine().trimmed();
        if (!savedIp.isEmpty()) {
            ip = savedIp;
        }
        file.close();
    }

    const QString urlString = QString("http://%1:8080/api/daq/center-freq").arg(ip);
    QNetworkRequest request{QUrl(urlString)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QNetworkReply* reply = m_networkManager->get(request);
    if (!reply) {
        return;
    }

    connect(reply, &QNetworkReply::finished, this, [guard, reply]()
    {
        if (!guard) {
            reply->deleteLater();
            return;
        }

        if (reply->error() == QNetworkReply::NoError) {
            const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject json = doc.object();

            if (json.contains("status") && json["status"].toString() == "ok" && json.contains("vfo_0_freq")) {
                const qint64 freqHz = qRound64(json["vfo_0_freq"].toDouble());
                const double freqMHz = static_cast<double>(freqHz) / 1000000.0;

                if (guard->ui && guard->ui->freqFromDF) {
                    guard->ui->freqFromDF->setText(
                        QString("Device DF  %1 MHz")
                            .arg(QString::number(freqMHz, 'f', 6))
                    );
                }
            }
            else if (guard->ui && guard->ui->freqFromDF) {
                guard->ui->freqFromDF->setText("Device DF  -- MHz");
            }
        }
        else if (guard->ui && guard->ui->freqFromDF) {
            guard->ui->freqFromDF->setText("Device DF  API Error");
        }

        reply->deleteLater();
    });
}

void GLSpectrumGUI::fetchDaqStatus()
{
    QPointer<GLSpectrumGUI> guard(this);

    if (!guard || !m_networkManager) {
        return;
    }

    const QString path = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);

    QFile syncFile(path + "/kraken_sync.txt");
    bool isSyncEnabled = false;

    if (syncFile.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        if (syncFile.readLine().trimmed() == "1") {
            isSyncEnabled = true;
        }

        syncFile.close();
    }

    if (!isSyncEnabled)
    {
        if (ui) {
            ui->connStatusLabel->setText(
                "<span style='color:#cc0000; font-size:16pt;'>&#9679;</span>"
            );

            ui->daqStatusLabel->setText(
                "<span style='color:#cc0000; font-size:16pt;'>&#9679;</span>"
            );
        }

        return;
    }

    QFile file(path + "/ip_device.txt");
    QString ip = "192.168.1.10";

    if (file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        const QString savedIp = file.readLine().trimmed();

        if (!savedIp.isEmpty()) {
            ip = savedIp;
        }

        file.close();
    }

    const QString urlString = QString("http://%1:9000/get_map_data").arg(ip);

    QNetworkRequest request{QUrl(urlString)};
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QNetworkReply* reply = m_networkManager->get(request);

    if (!reply) {
        return;
    }

    connect(reply, &QNetworkReply::finished,
        this,
        [guard, reply]()
        {
            if (!guard)
            {
                if (reply) {
                    reply->deleteLater();
                }

                return;
            }

            if (reply->error() == QNetworkReply::NoError)
            {
                if (guard->ui)
                {
                    guard->ui->connStatusLabel->setText(
                        "<span style='color:#00cc00; font-size:16pt;'>&#9679;</span>"
                    );
                }

                const QByteArray response = reply->readAll();
                const QJsonDocument doc = QJsonDocument::fromJson(response);
                const QJsonObject json = doc.object();

                if (json.contains("body_daq_conn_status"))
                {
                    const QString daqStatus = json["body_daq_conn_status"].toString();

                    if (guard->ui)
                    {
                        if (daqStatus.toLower() == "connected")
                        {
                            guard->ui->daqStatusLabel->setText(
                                "<span style='color:#00cc00; font-size:16pt;'>&#9679;</span>"
                            );
                        }
                        else
                        {
                            guard->ui->daqStatusLabel->setText(
                                QString("DAQ <span style='color:#ff9900; font-size:16pt;'>&#9679;</span> %1").arg(daqStatus)
                            );
                        }
                    }
                }
                else
                {
                    if (guard->ui)
                    {
                        guard->ui->daqStatusLabel->setText(
                            "DAQ <span style='color:#cc0000; font-size:16pt;'>&#9679;</span> Unknown"
                        );
                    }
                }
            }
            else
            {
                if (guard->ui)
                {
                    guard->ui->connStatusLabel->setText(
                        "Device <span style='color:#cc0000; font-size:16pt;'>&#9679;</span> API Error"
                    );

                    guard->ui->daqStatusLabel->setText(
                        "DAQ <span style='color:#cc0000; font-size:16pt;'>&#9679;</span> Unknown"
                    );
                }
            }

            if (reply) {
                reply->deleteLater();
            }
        });
}

void GLSpectrumGUI::on_gotoMarker_currentIndexChanged(int index)
{
	if (index <= 0) {
		return;
	}
	int i = 1;
	for (auto marker : m_settings.m_annoationMarkers)
	{
		if (marker.m_show != SpectrumAnnotationMarker::Hidden)
		{
			if (i == index)
			{
				emit requestCenterFrequency(marker.m_startFrequency + marker.m_bandwidth / 2);
				break;
			}
			i++;
		}
	}
	ui->gotoMarker->setCurrentIndex(0); // Redisplay "Goto..."
}

void GLSpectrumGUI::setAveragingCombo()
{
	int index = ui->averaging->currentIndex();
	ui->averaging->blockSignals(true);
	ui->averaging->clear();
	ui->averaging->addItem(QString("1"));
	uint64_t maxAveraging = SpectrumSettings::getMaxAveragingValue(
		m_settings.m_fftSize,
		m_settings.m_averagingMode
	);

	// Batasi averaging maksimum UI menjadi 200
	maxAveraging = qMin(maxAveraging, (uint64_t)200);

	for (int i = 0; i <= SpectrumSettings::getAveragingMaxScale(m_settings.m_averagingMode); i++)
	{
		QString s;
		int m = pow(10.0, i);
		uint64_t x = 2 * m;
		if (x > maxAveraging) {
			break;
		}
		setNumberStr(x, s);
		ui->averaging->addItem(s);
		x = 5 * m;
		if (x > maxAveraging) {
			break;
		}
		setNumberStr(x, s);
		ui->averaging->addItem(s);
		x = 10 * m;
		if (x > maxAveraging) {
			break;
		}
		setNumberStr(x, s);
		ui->averaging->addItem(s);
	}

	ui->averaging->setCurrentIndex(index >= ui->averaging->count() ? ui->averaging->count() - 1 : index);
	ui->averaging->blockSignals(false);
}

void GLSpectrumGUI::setNumberStr(int n, QString& s)
{
	if (n < 1000) {
		s = tr("%1").arg(n);
	}
	else if (n < 100000) {
		s = tr("%1k").arg(n / 1000);
	}
	else if (n < 1000000) {
		s = tr("%1e5").arg(n / 100000);
	}
	else if (n < 1000000000) {
		s = tr("%1M").arg(n / 1000000);
	}
	else {
		s = tr("%1G").arg(n / 1000000000);
	}
}

void GLSpectrumGUI::setNumberStr(float v, int decimalPlaces, QString& s)
{
	if (v < 1e-6) {
		s = tr("%1n").arg(v * 1e9, 0, 'f', decimalPlaces);
	}
	else if (v < 1e-3) {
		s = tr("%1µ").arg(v * 1e6, 0, 'f', decimalPlaces);
	}
	else if (v < 1.0) {
		s = tr("%1m").arg(v * 1e3, 0, 'f', decimalPlaces);
	}
	else if (v < 1e3) {
		s = tr("%1").arg(v, 0, 'f', decimalPlaces);
	}
	else if (v < 1e6) {
		s = tr("%1k").arg(v * 1e-3, 0, 'f', decimalPlaces);
	}
	else if (v < 1e9) {
		s = tr("%1M").arg(v * 1e-6, 0, 'f', decimalPlaces);
	}
	else {
		s = tr("%1G").arg(v * 1e-9, 0, 'f', decimalPlaces);
	}
}

void GLSpectrumGUI::setAveragingToolitp()
{
    if (m_glSpectrum)
    {
        QString s;
        int averagingIndex = m_settings.m_averagingMode == SpectrumSettings::AvgModeNone ? 0 : m_settings.m_averagingIndex;
        float overlapFactor = (m_settings.m_fftSize - m_settings.m_fftOverlap) / (float)m_settings.m_fftSize;
        float averagingTime = (m_settings.m_fftSize * (SpectrumSettings::getAveragingValue(averagingIndex, m_settings.m_averagingMode) == 0 ?
            1 :
            SpectrumSettings::getAveragingValue(averagingIndex, m_settings.m_averagingMode))) / (float) m_glSpectrum->getSampleRate();
        setNumberStr(averagingTime*overlapFactor, 2, s);
        ui->averaging->setToolTip(QString("Number of averaging samples (avg time: %1s)").arg(s));
    }
    else
    {
        ui->averaging->setToolTip(QString("Number of averaging samples"));
    }
}

void GLSpectrumGUI::setFFTSizeToolitp()
{
	if (m_glSpectrum)
	{
		QString s;
		setNumberStr((float)m_glSpectrum->getSampleRate() / m_settings.m_fftSize, 2, s);
		ui->fftSize->setToolTip(QString("FFT size (resolution: %1Hz)").arg(s));
	}
	else
	{
		ui->fftSize->setToolTip(QString("FFT size"));
	}
}

void GLSpectrumGUI::setFFTSize(int log2FFTSize)
{
	ui->fftSize->setCurrentIndex(
		log2FFTSize < SpectrumSettings::m_log2FFTSizeMin ?
		0
		: log2FFTSize > SpectrumSettings::m_log2FFTSizeMax ?
		SpectrumSettings::m_log2FFTSizeMax - SpectrumSettings::m_log2FFTSizeMin
		: log2FFTSize - SpectrumSettings::m_log2FFTSizeMin
	);
}

void GLSpectrumGUI::setMaximumOverlap()
{
    ui->fftOverlap->setMaximum(m_settings.m_fftSize -1);
    int value = ui->fftOverlap->value();
    ui->fftOverlap->setValue(value);
    ui->fftOverlap->setToolTip(tr("FFT overlap %1 %").arg((value/(float)m_settings.m_fftSize)*100.0f));

    if (m_glSpectrum) {
        m_glSpectrum->setFFTOverlap(value);
    }
}

bool GLSpectrumGUI::handleMessage(const Message& message)
{
	if (GLSpectrumView::MsgReportSampleRate::match(message))
	{
		setAveragingToolitp();
		setFFTSizeToolitp();
		return true;
	}
	else if (SpectrumVis::MsgConfigureSpectrumVis::match(message))
	{
		SpectrumVis::MsgConfigureSpectrumVis& cfg = (SpectrumVis::MsgConfigureSpectrumVis&)message;
		m_settings = cfg.getSettings();
		displaySettings();

		if (m_glSpectrum) {
			applySpectrumSettings();
		}

		return true;
	}
	else if (SpectrumVis::MsgConfigureWSpectrumOpenClose::match(message))
	{
		SpectrumVis::MsgConfigureWSpectrumOpenClose& notif = (SpectrumVis::MsgConfigureWSpectrumOpenClose&)message;
		ui->wsSpectrum->blockSignals(true);
		ui->wsSpectrum->doToggle(notif.getOpenClose());
		ui->wsSpectrum->blockSignals(false);
		return true;
	}
	else if (GLSpectrumView::MsgReportWaterfallShare::match(message))
	{
		const GLSpectrumView::MsgReportWaterfallShare& report = (const GLSpectrumView::MsgReportWaterfallShare&)message;
		m_settings.m_waterfallShare = report.getWaterfallShare();
		return true;
	}
	else if (GLSpectrumView::MsgReportFFTOverlap::match(message))
	{
		const GLSpectrumView::MsgReportFFTOverlap& report = (const GLSpectrumView::MsgReportFFTOverlap&)message;
		m_settings.m_fftOverlap = report.getOverlap();
		ui->fftOverlap->blockSignals(true);
		ui->fftOverlap->setValue(m_settings.m_fftOverlap);
		ui->fftOverlap->blockSignals(false);
		return true;
	}
	else if (GLSpectrumView::MsgReportPowerScale::match(message))
	{
		const GLSpectrumView::MsgReportPowerScale& report = (const GLSpectrumView::MsgReportPowerScale&)message;
		m_settings.m_refLevel = report.getRefLevel();
		m_settings.m_powerRange = report.getRange();
		ui->refLevel->blockSignals(true);
		ui->levelRange->blockSignals(true);
		ui->refLevel->setValue(m_settings.m_refLevel + m_calibrationShiftdB);
		ui->levelRange->setValue(m_settings.m_powerRange);
		ui->levelRange->blockSignals(false);
		ui->refLevel->blockSignals(false);
		return true;
	}
	else if (GLSpectrumView::MsgReportCalibrationShift::match(message))
	{
		const GLSpectrumView::MsgReportCalibrationShift& report = (GLSpectrumView::MsgReportCalibrationShift&)message;
		m_calibrationShiftdB = report.getCalibrationShiftdB();
		ui->refLevel->blockSignals(true);
		ui->refLevel->setValue(m_settings.m_refLevel + m_calibrationShiftdB);
		ui->refLevel->blockSignals(false);
		return true;
	}
	else if (GLSpectrumView::MsgReportHistogramMarkersChange::match(message))
	{
		const int expectedCols = 1 + 2 * static_cast<int>(m_glSpectrum->getHistogramMarkers().size());
		if (!m_histMarkersTable || m_histMarkersTable->columnCount() != expectedCols) {
			rebuildHistogramMarkersTable();
		}
		else {
			refreshHistogramMarkersTableData();
		}
		
		if (m_markersDialog) {
			m_markersDialog->updateWaterfallMarkersDisplay();
		}
		return true;
	}
	// marker
	else if (GLSpectrumView::MsgReportLivePowersTick::match(message))
	{
		// hanya refresh isi (lebih ringan dari rebuild)
		refreshHistogramMarkersTableData();
		return true;
	}
	else if (GLSpectrumView::MsgReportWaterfallMarkersChange::match(message))
	{
		const int expectedCols =
			1 + 2 * static_cast<int>(m_glSpectrum->getWaterfallMarkers().size());

		if (m_waterfallMarkersTable) {
			if (m_waterfallMarkersTable->columnCount() != expectedCols) {
				rebuildWaterfallMarkersTable();
			}
			else {
				refreshWaterfallMarkersTableData();
			}
		}

		if (m_markersDialog) {
			m_markersDialog->updateWaterfallMarkersDisplay();
		}
		return true;
	}
	else if (SpectrumVis::MsgStartStop::match(message))
	{
		const SpectrumVis::MsgStartStop& msg = (SpectrumVis::MsgStartStop&)message;
		ui->freeze->blockSignals(true);
		ui->freeze->doToggle(!msg.getStartStop()); // this is a freeze so stop is true
		ui->freeze->blockSignals(false);
		return true;
	}

	return false;
}

void GLSpectrumGUI::handleInputMessages()
{
	Message* message;

	while ((message = m_messageQueue.pop()) != 0)
	{
		if (handleMessage(*message))
		{
			delete message;
		}
	}
}

void GLSpectrumGUI::openWebsocketSpectrumSettingsDialog(const QPoint& p)
{
	WebsocketSpectrumSettingsDialog dialog(this);
	dialog.setAddress(m_settings.m_wsSpectrumAddress);
	dialog.setPort(m_settings.m_wsSpectrumPort);

	dialog.move(p);
	new DialogPositioner(&dialog, false);
	dialog.exec();

	if (dialog.hasChanged())
	{
		m_settings.m_wsSpectrumAddress = dialog.getAddress();
		m_settings.m_wsSpectrumPort = dialog.getPort();

		applySettings();
	}
}

void GLSpectrumGUI::openCalibrationPointsDialog(const QPoint& p)
{
	SpectrumCalibrationPointsDialog dialog(
		m_glSpectrum->getCalibrationPoints(),
		m_glSpectrum->getCalibrationInterpMode(),
		m_glSpectrum->getHistogramMarkers().size() > 0 ? &m_glSpectrum->getHistogramMarkers()[0] : nullptr,
		this
	);

	dialog.setCenterFrequency(m_glSpectrum->getCenterFrequency());
	connect(&dialog, SIGNAL(updateCalibrationPoints()), this, SLOT(updateCalibrationPoints()));
	dialog.move(p);
	new DialogPositioner(&dialog, false);
	dialog.exec();

	m_settings.m_histogramMarkers = m_glSpectrum->getHistogramMarkers();
	m_settings.m_waterfallMarkers = m_glSpectrum->getWaterfallMarkers();
	m_settings.m_annoationMarkers = m_glSpectrum->getAnnotationMarkers();
	m_settings.m_markersDisplay = m_glSpectrum->getMarkersDisplay();
	m_settings.m_calibrationPoints = m_glSpectrum->getCalibrationPoints();
	m_settings.m_calibrationInterpMode = m_glSpectrum->getCalibrationInterpMode();

	applySettings();
}

void GLSpectrumGUI::updateHistogramMarkers()
{
	if (m_glSpectrum) {
		m_glSpectrum->updateHistogramMarkers();

		rebuildHistogramMarkersTable();
		refreshHistogramMarkersTableData();
	}
}

void GLSpectrumGUI::updateWaterfallMarkers()
{
	if (m_glSpectrum) {
		m_glSpectrum->updateWaterfallMarkers();

		rebuildWaterfallMarkersTable();
		refreshWaterfallMarkersTableData();
	}
}

void GLSpectrumGUI::updateAnnotationMarkers()
{
	if (m_glSpectrum) {
		m_glSpectrum->updateAnnotationMarkers();
	}
}

void GLSpectrumGUI::updateMarkersDisplay()
{
	if (m_glSpectrum) {
		m_glSpectrum->updateMarkersDisplay();
	}
}

void GLSpectrumGUI::updateCalibrationPoints()
{
	if (m_glSpectrum) {
		m_glSpectrum->updateCalibrationPoints();
	}
}

void GLSpectrumGUI::on_measure_clicked(bool checked)
{
	(void)checked;

	SpectrumMeasurementsDialog measurementsDialog(
		m_glSpectrum,
		&m_settings,
		this
	);

	connect(&measurementsDialog, &SpectrumMeasurementsDialog::updateMeasurements, this, &GLSpectrumGUI::updateMeasurements);

	measurementsDialog.exec();
}

void GLSpectrumGUI::on_resetMeasurements_clicked(bool checked)
{
	(void)checked;

	if (m_glSpectrum) {
		m_glSpectrum->getMeasurements()->reset();
	}
}

void GLSpectrumGUI::updateMeasurements()
{
	ui->resetMeasurements->setVisible(m_settings.m_measurement >= SpectrumSettings::MeasurementChannelPower);
	if (m_glSpectrum)
	{
		m_glSpectrum->setMeasurementsVisible(m_settings.m_measurement != SpectrumSettings::MeasurementNone);
		m_glSpectrum->setMeasurementsPosition(m_settings.m_measurementsPosition);
		m_glSpectrum->setMeasurementParams(
			m_settings.m_measurement,
			m_settings.m_measurementCenterFrequencyOffset,
			m_settings.m_measurementBandwidth,
			m_settings.m_measurementChSpacing,
			m_settings.m_measurementAdjChBandwidth,
			m_settings.m_measurementHarmonics,
			m_settings.m_measurementPeaks,
			m_settings.m_measurementHighlight,
			m_settings.m_measurementPrecision
		);
	}
}

void GLSpectrumGUI::open_adsb()
{
	try {
		emit addChannel(this->rx_channel["ADSBDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_am()
{
	try {
		emit addChannel(this->rx_channel["AMDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_ssb()
{
	try {
		//emit addChannel(this->rx_channel["SSBDemod"]);
		emit addChannel(this->rx_channel["WDSPRx"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_wfm()
{
	try {
		emit addChannel(this->rx_channel["WFMDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_rdf()
{
	try {
		emit addChannel(this->rx_channel["RDFDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_ais()
{
	try {
		emit addChannel(this->rx_channel["AISDemod"]);
		emit requestAISFeature();
		emit addChannel(this->rx_channel["AISDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::open_nfm()
{
	try {
		emit addChannel(this->rx_channel["NFMDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::openIqRecord()
{
	try {
		emit addChannel(this->rx_channel["FileSink"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::openIqReplay()
{
	emit addIqReplaySignal();
}

void GLSpectrumGUI::openFrequencyScanner()
{
	try {
		emit addChannel(this->rx_channel["FreqScanner"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::openWidebandScanner()
{
	try {
		emit addChannel(this->rx_channel["WidebandScanner"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::openCW()
{
	try {
		emit addChannel(this->rx_channel["CWDemod"]);
	}
	catch (...) {
		;
	}
}

void GLSpectrumGUI::setRxChannel(QMap<QString, int>* rx_channel)
{
	qDebug() << "MainSpectrumGUI::setRxChannel";

	this->rx_channel.clear();

	for (auto i = rx_channel->cbegin(), end = rx_channel->cend(); i != end; ++i)
	{
		this->rx_channel[i.key()] = i.value();
		qDebug() << i.key() << " = " << i.value();
	}
}


// marker
qint64 GLSpectrumGUI::xToFrequency(int x) const
{
	if (!m_glSpectrum || m_glSpectrum->width() <= 0) return 0;
	const qint64 center = m_glSpectrum->getCenterFrequency();
	const qint64 spanHz = static_cast<qint64>(m_glSpectrum->getSampleRate());
	const qint64 start = center - spanHz / 2;
	double ratio = clamp01(x / static_cast<double>(m_glSpectrum->width()));
	return start + static_cast<qint64>(ratio * spanHz);
}

int GLSpectrumGUI::frequencyToX(qint64 f) const
{
	if (!m_glSpectrum || m_glSpectrum->width() <= 0) return 0;
	const qint64 center = m_glSpectrum->getCenterFrequency();
	const qint64 spanHz = static_cast<qint64>(m_glSpectrum->getSampleRate());
	const qint64 start = center - spanHz / 2;
	double ratio = (f - start) / static_cast<double>(spanHz);
	return static_cast<int>(ratio * m_glSpectrum->width());
}


// Hit-test marker di sekitar posisi klik
bool GLSpectrumGUI::pickMarkerAt(const QPoint& p)
{
	constexpr int tolPx = 8;
	m_dragKind = DragKind::None;
	m_dragIndex = -1;

	if (!m_glSpectrum) return false;

	// 1) Histogram markers
	auto& h = m_glSpectrum->getHistogramMarkers();
	for (int i = 0; i < h.size(); ++i) {
		if (!h[i].m_show) continue;
		int mx = frequencyToX(h[i].m_frequency);
		if (std::abs(mx - p.x()) <= tolPx) {
			m_dragKind = DragKind::Histogram;
			m_dragIndex = i;
			m_dragStartFreq = h[i].m_frequency;
			return true;
		}
	}

	// 2) Waterfall markers
	auto& w = m_glSpectrum->getWaterfallMarkers();
	for (int i = 0; i < w.size(); ++i) {
		if (!w[i].m_show) continue;
		int mx = frequencyToX(w[i].m_frequency);
		if (std::abs(mx - p.x()) <= tolPx) {
			m_dragKind = DragKind::Waterfall;
			m_dragIndex = i;
			m_dragStartFreq = w[i].m_frequency;
			return true;
		}
	}

	// 3) Annotation markers (drag di Start atau Center)
	auto& a = m_glSpectrum->getAnnotationMarkers();
	for (int i = 0; i < a.size(); ++i) {
		if (a[i].m_show == SpectrumAnnotationMarker::Hidden) continue;
		qint64 startF = a[i].m_startFrequency;
		qint64 centerF = a[i].m_startFrequency + a[i].m_bandwidth / 2;
		int xStart = frequencyToX(startF);
		int xCenter = frequencyToX(centerF);
		if (std::abs(xStart - p.x()) <= tolPx) {
			m_dragKind = DragKind::AnnotationStart;
			m_dragIndex = i;
			m_dragStartFreq = startF;
			return true;
		}
		if (std::abs(xCenter - p.x()) <= tolPx) {
			m_dragKind = DragKind::AnnotationCenter;
			m_dragIndex = i;
			m_dragStartFreq = centerF;
			return true;
		}
	}

	return false;
}

// Terapkan perubahan saat drag ke struktur marker & minta redraw
void GLSpectrumGUI::applyDragAt(const QPoint& p)
{
	if (!m_glSpectrum || m_dragKind == DragKind::None || m_dragIndex < 0) return;
	qint64 newFreq = xToFrequency(p.x());

	switch (m_dragKind) {
	case DragKind::Histogram: {
		auto& h = m_glSpectrum->getHistogramMarkers();
		if (m_dragIndex < h.size()) {
			h[m_dragIndex].m_frequency = newFreq;
			updateHistogramMarkers();
		}
		break;
	}
	case DragKind::Waterfall: {
		auto& w = m_glSpectrum->getWaterfallMarkers();
		if (m_dragIndex < w.size()) {
			w[m_dragIndex].m_frequency = newFreq;
			updateWaterfallMarkers();
		}
		break;
	}
	case DragKind::AnnotationStart: {
		auto& a = m_glSpectrum->getAnnotationMarkers();
		if (m_dragIndex < a.size()) {
			a[m_dragIndex].m_startFrequency = newFreq;
			updateAnnotationMarkers();
		}
		break;
	}
	case DragKind::AnnotationCenter: {
		auto& a = m_glSpectrum->getAnnotationMarkers();
		if (m_dragIndex < a.size()) {
			qint64 bw = a[m_dragIndex].m_bandwidth;
			a[m_dragIndex].m_startFrequency = newFreq - (bw / 2); 
			updateAnnotationMarkers();
		}
		break;
	}
	default: break;
	}
}

// Event filter aktif hanya ketika dialog marker terlihat
bool GLSpectrumGUI::eventFilter(QObject* obj, QEvent* ev)
{
    // Remember the most recently interacted channel plugin. Its ChannelMarker
    // represents the plugin inputFrequencyOffset for all standard RX channels.
    if (ev->type() == QEvent::FocusIn || ev->type() == QEvent::MouseButtonPress) {
        QWidget* widget = qobject_cast<QWidget*>(obj);
        while (widget) {
            if (auto* channelGUI = qobject_cast<ChannelGUI*>(widget)) {
                if (m_activeChannelGUI != channelGUI) {
                    m_activeChannelGUI = channelGUI;
                    if (ui && ui->dfActiveChannelLabel) {
                        ui->dfActiveChannelLabel->setText(
                            QString("Active: %1").arg(channelGUI->getTitle())
                        );
                        ui->dfActiveChannelLabel->setToolTip(
                            QString("Active channel: %1").arg(channelGUI->getTitle())
                        );
                    }
                    connect(channelGUI, &QObject::destroyed, this, [this](QObject* object) {
                        if (m_activeChannelGUI.data() == object) {
                            m_activeChannelGUI = nullptr;
                            if (ui && ui->dfActiveChannelLabel) {
                                ui->dfActiveChannelLabel->setText("Active: --");
                                ui->dfActiveChannelLabel->setToolTip("Plugin/channel whose frequency offset will be used by DF");
                            }
                        }
                    }, Qt::UniqueConnection);
                }
                break;
            }
            widget = widget->parentWidget();
        }
    }

    if ((obj == m_glSpectrum) && markersDragActive()) {
        if (ev->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(ev);
            if (me->button() == Qt::LeftButton) {
                if (pickMarkerAt(me->pos())) {
                    m_glSpectrum->setCursor(Qt::SizeHorCursor);
                    return true;
                }
            }
        }
        else if (ev->type() == QEvent::MouseMove) {
            auto* me = static_cast<QMouseEvent*>(ev);
            if ((me->buttons() & Qt::LeftButton) && m_dragKind != DragKind::None) {
                applyDragAt(me->pos());
                return true;
            }
        }
        else if (ev->type() == QEvent::MouseButtonRelease) {
            auto* me = static_cast<QMouseEvent*>(ev);
            if (me->button() == Qt::LeftButton && m_dragKind != DragKind::None) {
                applyDragAt(me->pos());
                m_dragKind = DragKind::None;
                m_dragIndex = -1;
                m_glSpectrum->unsetCursor();
                return true;
            }
        }
    }

    return QWidget::eventFilter(obj, ev);
}

bool GLSpectrumGUI::markersDragActive() const {
	return m_markersDialog && m_markersDialog->isVisible();
}


// table
class SDRGUI_API HistUnitsDelegate : public QStyledItemDelegate
{
public:
	enum Roles {
		UNITS_ROLE = Qt::UserRole,
		PRECISION_ROLE,
		SPEC_ROLE
	};

	HistUnitsDelegate(QObject* parent = nullptr)
		: QStyledItemDelegate(parent)
	{
	}

	QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		QString s = text(index);
		return QSize(width(s, option.fontMetrics) + 2, option.fontMetrics.height());
	}

	void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
	{
		QFontMetrics fm = painter->fontMetrics();

		QString s = text(index);
		int sWidth = width(s, fm);
		while ((sWidth > option.rect.width()) && !s.isEmpty())
		{
			s = s.mid(1);
			sWidth = width(s, fm);
		}

		int y = option.rect.y() + (option.rect.height()) - ((option.rect.height() - fm.ascent()) / 2); // vertical center

		QStyleOptionViewItem opt = option;
		initStyleOption(&opt, index);
		QPalette::ColorGroup cg = opt.state & QStyle::State_Enabled ? QPalette::Normal : QPalette::Disabled;
		painter->setPen(opt.palette.color(cg, QPalette::Text));

		painter->drawText(option.rect.x() + option.rect.width() - 1 - sWidth, y, s);
	}

private:
	int width(const QString& s, const QFontMetrics& fm) const
	{
		int left = s.size() > 0 ? fm.leftBearing(s[0]) : 0;
		int right = s.size() > 0 ? fm.rightBearing(s[s.size() - 1]) : 0;
		return fm.horizontalAdvance(s) + left + right;
	}

	QString text(const QModelIndex& index) const
	{
		const QString units = index.data(UNITS_ROLE).toString();
		QString s;
		if (units == "Hz")
		{
			s = formatEngineering(index.data().toLongLong());
		}
		else
		{
			const int precision = index.data(PRECISION_ROLE).toInt();
			const double d = index.data().toDouble();
			s = QString::number(d, 'f', precision);
		}
		return s + units;
	}

	// salin rumus format engineering dari referensi, tapi tetap private & lokal
	QString formatEngineering(int64_t value) const
	{
		if (value == 0) return "0";

		int64_t absValue = std::abs(value);
		QString digits = QString::number(absValue);
		int cnt = digits.size();

		QString point = QLocale::system().decimalPoint();
		QString group = QLocale::system().groupSeparator();
		int i;
		for (i = cnt - 3; i >= 4; i -= 3)
			digits = digits.insert(i, group);
		if (absValue >= 1000)
			digits = digits.insert(i, point);

		if (cnt > 9)      digits.append("G");
		else if (cnt > 6) digits.append("M");
		else if (cnt > 3) digits.append("k");

		if (value < 0) digits.insert(0, "-");
		return digits;
	}
};


QColor GLSpectrumGUI::markerHeaderColor(int idx) const
{
	static const QColor palette[] = {
		QColor(220, 0, 0),    // M1: merah
		QColor(0, 170, 0),    // M2: hijau
		QColor(230, 200, 0),  // M3: kuning
		QColor(0, 160, 255),  // M4: cyan-ish
		QColor(200, 0, 200),  // M5: magenta
		QColor(255, 128, 0)   // M6: oranye
	};
	return palette[idx % (int)(sizeof(palette) / sizeof(palette[0]))];
}

void GLSpectrumGUI::rebuildHistogramMarkersTable()
{
	if (!m_glSpectrum || !m_histMarkersTable) return;

	const auto& mk = m_glSpectrum->getHistogramMarkers();
	const int N = mk.size();
	const int cols = 1 + 2 * N;

	// show/hide tergantung ada marker atau tidak
	m_histMarkersTable->setVisible(N > 0);
	if (N == 0) {
		m_histMarkersTable->clear();
		m_histMarkersTable->setColumnCount(0);
		m_histMarkersTable->setRowCount(0);
		return;
	}

	m_histMarkersTable->clear();
	m_histMarkersTable->setColumnCount(cols);
	m_histMarkersTable->setRowCount(1);

	// Header labels
	const bool delta = m_glSpectrum && m_glSpectrum->getHistogramDeltaMode();

	int refIdx = 0;
	if (m_glSpectrum) {
		refIdx = m_glSpectrum->histogramReferenceIndex();
		if (refIdx < 0 || refIdx >= N) {
			refIdx = 0;
		}
	}

	QStringList hdr;
	hdr << "Histogram Markers";

	for (int i = 0; i < N; ++i) {
		int markerNo = i + 1;        
		int refNo = refIdx + 1;  

		if (delta && i != refIdx) {
			
			hdr << QString("ΔM%1 (F) to M%2")
				.arg(markerNo)
				.arg(refNo);
		}
		else {
			hdr << QString("M%1 (F)").arg(markerNo);
		}

		hdr << QString("M%1 (P)").arg(markerNo);
	}
	m_histMarkersTable->setHorizontalHeaderLabels(hdr);

	for (int c = 0; c < cols; ++c)
		m_histMarkersTable->setHorizontalHeaderItem(c, new QTableWidgetItem(hdr.value(c)));

	for (int i = 0; i < N; ++i) {
		QColor c = m_glSpectrum->getHistogramMarkers().at(i).m_markerColor;
		if (!c.isValid()) c = markerHeaderColor(i);
			if (auto* hF = m_histMarkersTable->horizontalHeaderItem(1 + 2 * i)) {
				hF->setBackground(QBrush(c));
				hF->setForeground(QBrush(Qt::black));
			}
		if (auto* hP = m_histMarkersTable->horizontalHeaderItem(1 + 2 * i + 1)) {
			hP->setBackground(QBrush(c));
			hP->setForeground(QBrush(Qt::black));
		}
	}

	m_histMarkersTable->setItem(0, 0, new QTableWidgetItem("Histogram Marker"));

	// Siapkan cell-item dan pasang UnitsDelegate seperti m_peakTable
	for (int i = 0; i < N; ++i) {
		auto* itF = new QTableWidgetItem(); itF->setFlags(Qt::ItemIsEnabled);
		itF->setData(HistUnitsDelegate::UNITS_ROLE, "Hz");
		itF->setData(HistUnitsDelegate::PRECISION_ROLE, 0);

		auto* itP = new QTableWidgetItem(); itP->setFlags(Qt::ItemIsEnabled);

		itP->setData(HistUnitsDelegate::UNITS_ROLE, " dB");
		itP->setData(HistUnitsDelegate::PRECISION_ROLE, 1);

		m_histMarkersTable->setItem(0, 1 + 2 * i, itF);
		m_histMarkersTable->setItem(0, 1 + 2 * i + 1, itP);
	}

	// Delegate per kolom (signature benar: (int, QAbstractItemDelegate*))
	for (int c = 0; c < cols; ++c)
		m_histMarkersTable->setItemDelegateForColumn(c, new HistUnitsDelegate(m_histMarkersTable));


	// Isi data pertama kali
	refreshHistogramMarkersTableData();
	m_histMarkersTable->resizeColumnsToContents();

	// atur tinggi supaya 1 baris + header selalu terlihat (tidak kolaps)
	int h = m_histMarkersTable->horizontalHeader()->height()
		+ (m_histMarkersTable->rowCount() ? m_histMarkersTable->rowHeight(0) : 0)
		+ 6; // padding kecil
	m_histMarkersTable->setFixedHeight(h);
}

void GLSpectrumGUI::refreshHistogramMarkersTableData()
{
	if (!m_glSpectrum || !m_histMarkersTable) return;

	const auto& mk = m_glSpectrum->getHistogramMarkers();
	const int N = static_cast<int>(mk.size());
	if (N == 0) {
		m_histMarkersTable->setVisible(false);
		return;
	}

	const bool delta = m_glSpectrum && m_glSpectrum->getHistogramDeltaMode();

	int refIdx = 0;
	if (m_glSpectrum) {
		refIdx = m_glSpectrum->histogramReferenceIndex();
		if (refIdx < 0 || refIdx >= N)
			refIdx = 0;
	}

	for (int i = 0; i < N; ++i) {
		qint64 fDisplay = mk.at(i).m_frequency; // absolut default

		if (delta && i != refIdx) {
			fDisplay = mk.at(i).m_frequency - mk.at(refIdx).m_frequency;
		}

		if (auto* itF = m_histMarkersTable->item(0, 1 + 2 * i)) {
			itF->setData(Qt::DisplayRole, QVariant(static_cast<qlonglong>(fDisplay)));
			itF->setTextAlignment(Qt::AlignCenter);
		}

		// Power (P) tetap seperti sebelumnya
		if (auto* itP = m_histMarkersTable->item(0, 1 + 2 * i + 1)) {
			const double liveP = static_cast<double>(m_glSpectrum->getHistogramLivePowerAtIndex(i));
			if (std::isfinite(liveP)) {
				itP->setData(Qt::DisplayRole, QVariant(liveP));
			}
			else if (!mk.at(i).m_powerStr.isEmpty()) {
				itP->setData(Qt::DisplayRole, QVariant(static_cast<double>(mk.at(i).m_power)));
			}
			else {
				itP->setData(Qt::DisplayRole, QVariant());
				itP->setText("-");
			}
			itP->setTextAlignment(Qt::AlignCenter);
		}
	}
}

void GLSpectrumGUI::rebuildWaterfallMarkersTable()
{
	if (!m_glSpectrum || !m_waterfallMarkersTable) return;

	const auto& mk = m_glSpectrum->getWaterfallMarkers();
	const int N = mk.size();
	const int cols = 1 + 2 * N; // [Title] + (F,T) per marker

	m_waterfallMarkersTable->setVisible(N > 0);
	if (N == 0) {
		m_waterfallMarkersTable->clear();
		m_waterfallMarkersTable->setColumnCount(0);
		m_waterfallMarkersTable->setRowCount(0);
		return;
	}

	m_waterfallMarkersTable->clear();
	m_waterfallMarkersTable->setColumnCount(cols);
	m_waterfallMarkersTable->setRowCount(1);

	// Header labels: M1 = F + Time absolute, M2+ = F absolute + ΔTime vs M1
	QStringList hdr;
	hdr << "Waterfall Markers";
	for (int i = 0; i < N; ++i) {
		hdr << QString("M%1 (F)").arg(i + 1);
		if (i == 0)
			hdr << QString("M1 (T)");
		else
			hdr << QString("ΔM%1 (T) to ΔM1").arg(i + 1);
	}
	m_waterfallMarkersTable->setHorizontalHeaderLabels(hdr);

	for (int c = 0; c < cols; ++c) {
		m_waterfallMarkersTable->setHorizontalHeaderItem(c, new QTableWidgetItem(hdr.value(c)));
	}

	// Header colors: sama dengan warna marker (fallback ke palette lokal bila belum di-set)
	for (int i = 0; i < N; ++i) {
		QColor c = mk.at(i).m_markerColor;
		if (!c.isValid()) c = markerHeaderColor(i);

		if (auto* hF = m_waterfallMarkersTable->horizontalHeaderItem(1 + 2 * i)) {
			hF->setBackground(QBrush(c));
			hF->setForeground(QBrush(Qt::black));
		}
		if (auto* hT = m_waterfallMarkersTable->horizontalHeaderItem(1 + 2 * i + 1)) {
			hT->setBackground(QBrush(c));
			hT->setForeground(QBrush(Qt::black));
		}
	}

	// Kolom 0 = judul baris
	m_waterfallMarkersTable->setItem(0, 0, new QTableWidgetItem("Waterfall Marker"));

	// Siapkan cell-item + units untuk delegate
	for (int i = 0; i < N; ++i) {
		auto* itF = new QTableWidgetItem();
		itF->setFlags(Qt::ItemIsEnabled);
		itF->setData(HistUnitsDelegate::UNITS_ROLE, "Hz");
		itF->setData(HistUnitsDelegate::PRECISION_ROLE, 0);

		auto* itT = new QTableWidgetItem();
		itT->setFlags(Qt::ItemIsEnabled);
		itT->setData(HistUnitsDelegate::UNITS_ROLE, " M");
		itT->setData(HistUnitsDelegate::PRECISION_ROLE, 3);

		m_waterfallMarkersTable->setItem(0, 1 + 2 * i, itF);
		m_waterfallMarkersTable->setItem(0, 1 + 2 * i + 1, itT);
	}

	// Delegate untuk seluruh kolom (sama seperti histogram)
	for (int c = 0; c < cols; ++c) {
		m_waterfallMarkersTable->setItemDelegateForColumn(c, new HistUnitsDelegate(m_waterfallMarkersTable));
	}

	// Isi data
	refreshWaterfallMarkersTableData();
	m_waterfallMarkersTable->resizeColumnsToContents();

	int h = m_waterfallMarkersTable->horizontalHeader()->height()
		+ (m_waterfallMarkersTable->rowCount() ? m_waterfallMarkersTable->rowHeight(0) : 0)
		+ 6;
	m_waterfallMarkersTable->setFixedHeight(h);
}

void GLSpectrumGUI::refreshWaterfallMarkersTableData()
{
	if (!m_glSpectrum || !m_waterfallMarkersTable) return;

	const auto& mk = m_glSpectrum->getWaterfallMarkers();
	const int N = static_cast<int>(mk.size());
	if (N == 0) {
		m_waterfallMarkersTable->setVisible(false);
		return;
	}

	for (int i = 0; i < N; ++i) {
		int refIdxT = 0;
		if (m_glSpectrum) {
			refIdxT = m_glSpectrum->waterfallReferenceIndex();
			if (refIdxT < 0 || refIdxT >= N)
				refIdxT = 0;
		}

		// Frequency: selalu absolut
		if (auto* itF = m_waterfallMarkersTable->item(0, 1 + 2 * i)) {
			itF->setData(Qt::DisplayRole, QVariant(static_cast<qlonglong>(mk.at(i).m_frequency)));
			itF->setTextAlignment(Qt::AlignCenter);
		}

		// Time: M1 absolute, M2+ delta vs M1
		if (auto* itT = m_waterfallMarkersTable->item(0, 1 + 2 * i + 1)) {
			double tDisplay = 0.0;
			if (i == 0) {
				tDisplay = mk.at(i).m_time * 1000.0; // absolute time
			}
			else {
				tDisplay = mk.at(i).m_time - mk.at(0).m_time * 1000.0; // delta terhadap M1
			}

			itT->setData(Qt::DisplayRole, QVariant(tDisplay));
			itT->setTextAlignment(Qt::AlignCenter);
		}
	}
}
