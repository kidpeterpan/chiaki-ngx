// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#include "translator/translatormanager.h"

#include "translator/cloudbackends.h"
#include "translator/cloudocr.h"
#include "translator/screenai.h"
#include "translator/shortcuts.h"
#include "translator/preferences.h"
#include "translator/overlaygeometry.h"

#include <trans/DictLookup.hpp>
#include <trans/Languages.hpp>
#include <trans/NllbBackend.hpp>
#include <trans/OcrEngine.hpp>
#include <trans/TranslatorPipeline.hpp>
#include <trans/Types.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>
#include <QUrl>
#include <qqml.h>

#include "controllermanager.h"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <cmath>

namespace {

constexpr int64_t kTapIntervalMs = 100;
constexpr int kBacklogLimit = 50;

bool ToTranslatorFormat(int format, trans::PixelFormat &out)
{
	switch (format)
	{
	case AV_PIX_FMT_NV12:
		out = trans::PixelFormat::NV12;
		return true;
	case AV_PIX_FMT_YUV420P:
		out = trans::PixelFormat::I420;
		return true;
	case AV_PIX_FMT_P010LE:
		out = trans::PixelFormat::P010;
		return true;
	case AV_PIX_FMT_RGBA:
		out = trans::PixelFormat::RGBA;
		return true;
	case AV_PIX_FMT_BGRA:
		out = trans::PixelFormat::BGRA;
		return true;
	case AV_PIX_FMT_GRAY8:
		out = trans::PixelFormat::GRAY8;
		return true;
	default:
		return false;
	}
}

trans::OcrPreprocess ParsePreprocess(const QString &value)
{
	if (value == QStringLiteral("threshold"))
		return trans::OcrPreprocess::Threshold;
	if (value == QStringLiteral("none"))
		return trans::OcrPreprocess::None;
	return trans::OcrPreprocess::Contrast;
}

} // namespace

TranslatorManager::TranslatorManager(QObject *parent) : QObject(parent)
{
	qmlRegisterSingletonInstance("org.streetpea.chiaking", 1, 0, "Translator", this);

	QSettings settings;
	enabled_.store(settings.value(QStringLiteral("translator/enabled"), false).toBool());
	overlay_visible_ = settings.value(QStringLiteral("translator/overlay_visible"), true).toBool();
	overlay_placement_ = settings.value(QStringLiteral("translator/overlay_placement"),
		QStringLiteral("inplace")).toString();
	if (overlay_placement_ != QStringLiteral("bottom"))
		overlay_placement_ = QStringLiteral("inplace");
	if (settings.contains(QStringLiteral("translator/backend")))
		backend_id_ = settings.value(QStringLiteral("translator/backend")).toString();
	else
		backend_id_ = QString::fromLatin1(translator::defaultBackendId(
			!settings.value(QStringLiteral("translator/api_key/gemini")).toString().trimmed().isEmpty()));
	ocr_provider_ = settings.value(QStringLiteral("translator/ocr"), QStringLiteral("paddle")).toString();
	if (!ocrProviderIds().contains(ocr_provider_))
		ocr_provider_ = QStringLiteral("paddle");
	ocr_api_key_ = settings.value(QStringLiteral("translator/ocr_api_key")).toString();
	auto load_shortcut = [&settings](const char *key, const QString &fallback) {
		const QString stored = settings.value(QString::fromLatin1(key), fallback).toString();
		if (stored.trimmed().isEmpty())
			return QString();
		const QString normalized = translator::normalizeShortcut(stored);
		return normalized.isEmpty() ? fallback : normalized;
	};
	shortcut_enable_ = load_shortcut("translator/shortcut/enable", QStringLiteral("F11"));
	shortcut_translate_ = load_shortcut("translator/shortcut/translate", QStringLiteral("F13"));
	shortcut_overlay_ = load_shortcut("translator/shortcut/overlay", QStringLiteral("F14"));
	shortcut_backlog_ = load_shortcut("translator/shortcut/backlog", QStringLiteral("F15"));
	shortcut_settings_ = load_shortcut("translator/shortcut/settings", QStringLiteral("F12"));
	overlay_auto_hide_seconds_ = translator::clampOverlayAutoHideSeconds(
		settings.value(QStringLiteral("translator/overlay_auto_hide_seconds"), 6).toInt());
	scan_interval_ms_ = translator::clampScanIntervalMs(
		settings.value(QStringLiteral("translator/scan_interval_ms"), 100).toInt());
	stable_ms_ = translator::clampStableMs(
		settings.value(QStringLiteral("translator/stable_ms"), 250).toInt());
	overlay_font_family_ = settings.value(QStringLiteral("translator/overlay_font_family")).toString();
	overlay_font_size_ = translator::clampOverlayFontSize(
		settings.value(QStringLiteral("translator/overlay_font_size"), 0).toInt());
	live_translation_.store(settings.value(QStringLiteral("translator/live"), true).toBool());
	overlay_show_source_ = settings.value(QStringLiteral("translator/overlay_show_source"), true).toBool();
	overlay_box_opacity_ = translator::clampOverlayBoxOpacity(
		settings.value(QStringLiteral("translator/overlay_box_opacity"), 80).toInt());
	// A stored value that is not in the language table (older build, hand-edited settings) falls back to the default.
	target_language_ = QString::fromUtf8(trans::languageOrDefault(
		settings.value(QStringLiteral("translator/target")).toString().toStdString()).code);
	// Same for the source, except an unknown value means auto, not the first table row.
	source_language_ = QString::fromStdString(trans::sourceOrAuto(
		settings.value(QStringLiteral("translator/source")).toString().toStdString()));
	preprocess_ = settings.value(QStringLiteral("translator/preprocess"), QStringLiteral("contrast")).toString();
	nllb_model_path_ = settings.value(QStringLiteral("translator/nllb_model"),
		qEnvironmentVariable("CHIAKI_TRANSLATOR_NLLB_MODEL")).toString();
	preset_name_ = settings.value(QStringLiteral("translator/preset"), QStringLiteral("default")).toString();
	if (preset_name_.isEmpty())
		preset_name_ = QStringLiteral("default");

	roi_x_ = settings.value(QStringLiteral("translator/preset/") + preset_name_ + QStringLiteral("/x"), roi_x_).toDouble();
	roi_y_ = settings.value(QStringLiteral("translator/preset/") + preset_name_ + QStringLiteral("/y"), roi_y_).toDouble();
	roi_w_ = settings.value(QStringLiteral("translator/preset/") + preset_name_ + QStringLiteral("/w"), roi_w_).toDouble();
	roi_h_ = settings.value(QStringLiteral("translator/preset/") + preset_name_ + QStringLiteral("/h"), roi_h_).toDouble();

	ocr_ = trans::createOnnxOcrEngine();
	dictionary_ = std::make_unique<trans::JmDict>();
	pipeline_ = std::make_unique<trans::TranslatorPipeline>();

	connect(ControllerManager::GetInstance(), &ControllerManager::PaddleButton, this,
		[this](int paddle, bool pressed) {
			if (!pressed)
				return;
			switch (paddle)
			{
			case 1: // L4: translate now
				manualTranslate();
				break;
			case 2: // R4: show/hide translated subtitles
				toggleOverlay();
				break;
			case 3: // L5: dialogue backlog
				toggleBacklog();
				break;
			case 4: // R5: adjust the ROI
				setRoiSelectionActive(!roiSelectionActive());
				break;
			default:
				break;
			}
		});

	if (!ocr_)
		status_text_ = QStringLiteral("OCR backend unavailable: rebuild with ONNX Runtime");
	else
		status_text_ = QStringLiteral("Translator idle");
}

TranslatorManager::~TranslatorManager()
{
	alive_.store(false);
	{
		std::lock_guard<std::mutex> lock(pipeline_mutex_);
		if (pipeline_)
			pipeline_->stop();
	}
	cloud_backend_.reset();
	backend_.reset();
	dictionary_.reset();
}

QString TranslatorManager::settingsKey(const QString &suffix) const
{
	return QStringLiteral("translator/") + suffix;
}

QString TranslatorManager::assetPath(const QString &relative) const
{
	QStringList roots;
	const QByteArray environment = qgetenv("CHIAKI_TRANSLATOR_ASSETS");
	if (!environment.isEmpty())
		roots << QString::fromLocal8Bit(environment);
	const QString app_dir = QCoreApplication::applicationDirPath();
	roots << app_dir + QStringLiteral("/translator");
	roots << app_dir + QStringLiteral("/../share/chiaki-ngx/translator");
	// Keep the pre-rename install location working for packaged builds.
	roots << app_dir + QStringLiteral("/../share/chiaki-ng/translator");
	roots << app_dir + QStringLiteral("/../Resources/translator");
	roots << QDir::currentPath() + QStringLiteral("/assets");
	roots << QDir::currentPath() + QStringLiteral("/translator_core/assets");

	for (const QString &root : roots)
	{
		const QString candidate = QDir(root).filePath(relative);
		if (QFileInfo::exists(candidate))
			return candidate;
	}
	return {};
}

qreal TranslatorManager::clampUnit(qreal value) const
{
	return std::clamp(value, 0.0, 1.0);
}

trans::Rect TranslatorManager::pixelRoi(int width, int height) const
{
	if (width <= 0 || height <= 0)
		return {};
	const int x = static_cast<int>(std::lround(roi_x_ * width));
	const int y = static_cast<int>(std::lround(roi_y_ * height));
	const int w = std::max(8, static_cast<int>(std::lround(roi_w_ * width)));
	const int h = std::max(8, static_cast<int>(std::lround(roi_h_ * height)));
	return trans::Rect{std::max(0, std::min(x, width - 8)), std::max(0, std::min(y, height - 8)),
		std::min(w, width), std::min(h, height)};
}

QVariantMap TranslatorManager::roiNormalized() const
{
	std::lock_guard<std::mutex> lock(roi_mutex_);
	QVariantMap map;
	map.insert(QStringLiteral("x"), roi_x_);
	map.insert(QStringLiteral("y"), roi_y_);
	map.insert(QStringLiteral("width"), roi_w_);
	map.insert(QStringLiteral("height"), roi_h_);
	return map;
}

void TranslatorManager::saveRoi()
{
	QSettings settings;
	const QString prefix = QStringLiteral("translator/preset/") + preset_name_;
	settings.setValue(prefix + QStringLiteral("/x"), roi_x_);
	settings.setValue(prefix + QStringLiteral("/y"), roi_y_);
	settings.setValue(prefix + QStringLiteral("/w"), roi_w_);
	settings.setValue(prefix + QStringLiteral("/h"), roi_h_);
	settings.setValue(QStringLiteral("translator/preset"), preset_name_);
	QStringList names = settings.value(QStringLiteral("translator/preset_names")).toStringList();
	if (!names.contains(preset_name_))
		names.append(preset_name_);
	settings.setValue(QStringLiteral("translator/preset_names"), names);
	settings.sync();
}

void TranslatorManager::setEnabled(bool enabled)
{
	if (enabled_.load() == enabled)
		return;
	enabled_.store(enabled);
	QSettings settings;
	settings.setValue(QStringLiteral("translator/enabled"), enabled);
	if (enabled)
		prepare();
	else
		shutdown();
	emit enabledChanged();
}

void TranslatorManager::setOverlayVisible(bool visible)
{
	if (overlay_visible_ == visible)
		return;
	overlay_visible_ = visible;
	QSettings().setValue(QStringLiteral("translator/overlay_visible"), visible);
	emit overlayVisibleChanged();
}

void TranslatorManager::setOverlayPlacement(const QString &placement)
{
	const QString normalized = placement == QStringLiteral("bottom") ? QStringLiteral("bottom")
		: QStringLiteral("inplace");
	if (overlay_placement_ == normalized)
		return;
	overlay_placement_ = normalized;
	QSettings().setValue(QStringLiteral("translator/overlay_placement"), overlay_placement_);
	emit overlayPlacementChanged();
}

void TranslatorManager::setBacklogVisible(bool visible)
{
	if (backlog_visible_ == visible)
		return;
	backlog_visible_ = visible;
	emit backlogVisibleChanged();
}

void TranslatorManager::setRoiSelectionActive(bool active)
{
	if (roi_selection_active_.load() == active)
		return;
	roi_selection_active_.store(active);
	emit roiSelectionActiveChanged();
}

void TranslatorManager::setBackendId(const QString &backend_id)
{
	if (backend_id_ == backend_id)
		return;
	backend_id_ = backend_id;
	QSettings().setValue(QStringLiteral("translator/backend"), backend_id_);
	emit backendIdChanged();
}

void TranslatorManager::setOcrProvider(const QString &provider)
{
	if (!ocrProviderIds().contains(provider) || ocr_provider_ == provider)
		return;
	ocr_provider_ = provider;
	QSettings().setValue(QStringLiteral("translator/ocr"), ocr_provider_);
	emit ocrProviderChanged();
	emit sourceLanguageNoteChanged();
}

void TranslatorManager::setOcrApiKey(const QString &key)
{
	if (ocr_api_key_ == key)
		return;
	ocr_api_key_ = key;
	QSettings().setValue(QStringLiteral("translator/ocr_api_key"), ocr_api_key_);
	emit ocrApiKeyChanged();
}

bool TranslatorManager::setShortcuts(const QString &enable, const QString &translate,
	const QString &overlay, const QString &backlog, const QString &settings)
{
	const QString inputs[5] = {enable, translate, overlay, backlog, settings};
	const char *keys[5] = {"translator/shortcut/enable", "translator/shortcut/translate",
		"translator/shortcut/overlay", "translator/shortcut/backlog", "translator/shortcut/settings"};
	const QStringList values = {enable, translate, overlay, backlog, settings};
	const QString problem = translator::shortcutSetError(values);
	if (!problem.isEmpty())
	{
		setStatus(problem);
		return false;
	}
	QString normalized[5];
	for (int index = 0; index < 5; ++index)
		normalized[index] = translator::normalizeShortcut(inputs[index]);
	shortcut_enable_ = normalized[0];
	shortcut_translate_ = normalized[1];
	shortcut_overlay_ = normalized[2];
	shortcut_backlog_ = normalized[3];
	shortcut_settings_ = normalized[4];
	QSettings settings_store;
	for (int index = 0; index < 5; ++index)
		settings_store.setValue(QString::fromLatin1(keys[index]), normalized[index]);
	emit shortcutsChanged();
	setStatus(QStringLiteral("Hotkeys saved"));
	return true;
}

void TranslatorManager::resetShortcuts()
{
	setShortcuts(QStringLiteral("F11"), QStringLiteral("F13"), QStringLiteral("F14"),
		QStringLiteral("F15"), QStringLiteral("F12"));
}

void TranslatorManager::toggleEnabled()
{
	setEnabled(!enabled_.load());
}

void TranslatorManager::setLiveTranslation(bool live)
{
	if (live_translation_.load() != live)
	{
		live_translation_.store(live);
		QSettings().setValue(QStringLiteral("translator/live"), live);
		{
			std::lock_guard<std::mutex> lock(pipeline_mutex_);
			if (pipeline_)
				pipeline_->setManualOnly(!live);
		}
		emit liveTranslationChanged();
	}
	if (live && !enabled_.load())
		setEnabled(true);
}

// LIVE -> MANUAL; MANUAL or OFF -> LIVE.
void TranslatorManager::toggleLive()
{
	setLiveTranslation(!(enabled_.load() && live_translation_.load()));
}

void TranslatorManager::setOverlayShowSource(bool show)
{
	if (overlay_show_source_ == show)
		return;
	overlay_show_source_ = show;
	QSettings().setValue(QStringLiteral("translator/overlay_show_source"), show);
	emit overlayStyleChanged();
}

void TranslatorManager::setOverlayBoxOpacity(int percent)
{
	const int clamped = translator::clampOverlayBoxOpacity(percent);
	if (overlay_box_opacity_ == clamped)
		return;
	overlay_box_opacity_ = clamped;
	QSettings().setValue(QStringLiteral("translator/overlay_box_opacity"), clamped);
	emit overlayStyleChanged();
}

void TranslatorManager::setOverlayAutoHideSeconds(int seconds)
{
	const int clamped = translator::clampOverlayAutoHideSeconds(seconds);
	if (overlay_auto_hide_seconds_ == clamped)
		return;
	overlay_auto_hide_seconds_ = clamped;
	QSettings().setValue(QStringLiteral("translator/overlay_auto_hide_seconds"), clamped);
	emit overlayAutoHideSecondsChanged();
}

void TranslatorManager::setOverlayFontFamily(const QString &family)
{
	if (overlay_font_family_ == family)
		return;
	overlay_font_family_ = family;
	QSettings().setValue(QStringLiteral("translator/overlay_font_family"), overlay_font_family_);
	emit overlayFontChanged();
}

void TranslatorManager::setOverlayFontSize(int pixels)
{
	const int clamped = translator::clampOverlayFontSize(pixels);
	if (overlay_font_size_ == clamped)
		return;
	overlay_font_size_ = clamped;
	QSettings().setValue(QStringLiteral("translator/overlay_font_size"), overlay_font_size_);
	emit overlayFontChanged();
}

void TranslatorManager::setScanIntervalMs(int milliseconds)
{
	const int clamped = translator::clampScanIntervalMs(milliseconds);
	if (scan_interval_ms_ == clamped)
		return;
	scan_interval_ms_ = clamped;
	QSettings().setValue(QStringLiteral("translator/scan_interval_ms"), clamped);
	emit timingChanged();
}

void TranslatorManager::setStableMs(int milliseconds)
{
	const int clamped = translator::clampStableMs(milliseconds);
	if (stable_ms_ == clamped)
		return;
	stable_ms_ = clamped;
	QSettings().setValue(QStringLiteral("translator/stable_ms"), clamped);
	emit timingChanged();
}

QString TranslatorManager::shortcutFromKey(int key, int modifiers) const
{
	return translator::shortcutFromKey(key, modifiers);
}

QVariantMap TranslatorManager::videoViewport(qreal frameAspect, qreal windowAspect,
	int mode, qreal zoomFactor) const
{
	const translator::OverlayRect rect = translator::videoContentRect(frameAspect, windowAspect,
		mode, zoomFactor);
	QVariantMap map;
	map.insert(QStringLiteral("x"), rect.x);
	map.insert(QStringLiteral("y"), rect.y);
	map.insert(QStringLiteral("width"), rect.width);
	map.insert(QStringLiteral("height"), rect.height);
	return map;
}

void TranslatorManager::showSettings()
{
	emit settingsRequested();
}

QVariantList TranslatorManager::targetLanguages() const
{
	QVariantList list;
	for (const trans::LanguageInfo &info : trans::languages())
	{
		list.append(QVariantMap{
			{QStringLiteral("code"), QString::fromUtf8(info.code)},
			{QStringLiteral("name"), QString::fromUtf8(info.name)},
		});
	}
	return list;
}

QString TranslatorManager::targetLanguageName() const
{
	return QString::fromUtf8(trans::languageOrDefault(target_language_.toStdString()).name);
}

void TranslatorManager::setTargetLanguage(const QString &language)
{
	const trans::LanguageInfo *info = trans::findLanguage(language.toStdString());
	if (!info)
		return;
	const QString code = QString::fromUtf8(info->code);
	if (target_language_ == code)
		return;
	target_language_ = code;
	QSettings().setValue(QStringLiteral("translator/target"), target_language_);
	emit targetLanguageChanged();
	emit sourceLanguageNoteChanged();
}

QVariantList TranslatorManager::sourceLanguages() const
{
	QVariantList list;
	list.append(QVariantMap{
		{QStringLiteral("code"), QString::fromUtf8(trans::kAutoLanguage)},
		{QStringLiteral("name"), QStringLiteral("Auto-detect")},
	});
	list.append(targetLanguages());
	return list;
}

QString TranslatorManager::sourceLanguageName() const
{
	if (const trans::LanguageInfo *info = trans::findLanguage(source_language_.toStdString()))
		return QString::fromUtf8(info->name);
	return QString::fromUtf8(trans::kAutoLanguage);
}

void TranslatorManager::setSourceLanguage(const QString &language)
{
	const std::string key = language.toStdString();
	if (!trans::isAutoLanguage(key) && !trans::findLanguage(key))
		return;
	const QString code = QString::fromStdString(trans::sourceOrAuto(key));
	if (source_language_ == code)
		return;
	source_language_ = code;
	QSettings().setValue(QStringLiteral("translator/source"), source_language_);
	emit sourceLanguageChanged();
	emit sourceLanguageNoteChanged();
}

QString TranslatorManager::sourceLanguageNote() const
{
	// PaddleOCR (Japan rec) and RapidOCR are the only OCR choices whose models are limited to a few scripts.
	const bool local_ocr_limited = ocr_provider_ == QStringLiteral("paddle") ||
		ocr_provider_ == QStringLiteral("rapidocr");
	switch (trans::sourceWarning(source_language_.toStdString(), target_language_.toStdString(), local_ocr_limited))
	{
		case trans::SourceWarning::SameAsTarget:
			return QStringLiteral("Translate from and Translate into are the same language, so nothing useful will be translated.");
		case trans::SourceWarning::LocalOcrCannotRead:
			return QStringLiteral("%1 text cannot be read by the built-in OCR models (Japanese, Chinese and Latin letters). "
				"Pick Chrome Screen AI or a cloud OCR.").arg(sourceLanguageName());
		case trans::SourceWarning::None:
			break;
	}
	return {};
}

void TranslatorManager::setStatus(const QString &status)
{
	if (status_text_ == status)
		return;
	status_text_ = status;
	emit statusTextChanged();
}

void TranslatorManager::ensureDictionary()
{
	if (dictionary_ready_ || !dictionary_)
		return;
	const QString path = assetPath(QStringLiteral("dict/jmdict.db"));
	if (path.isEmpty())
	{
		setStatus(QStringLiteral("JMdict database missing (assets/dict/jmdict.db)"));
		return;
	}
	std::string error;
	if (!dictionary_->open(path.toStdString(), &error))
	{
		setStatus(QStringLiteral("Failed to open JMdict: %1").arg(QString::fromStdString(error)));
		return;
	}
	dictionary_ready_ = true;
	emit dictionaryReadyChanged();
}

bool TranslatorManager::ensureBackend()
{
	cloud_backend_.reset();
	backend_.reset();

	if (ocr_provider_ == QStringLiteral("gemini-vision"))
	{
		// The OCR call already returns the translation; no second backend is needed.
		backend_ = std::make_shared<trans::NullTranslatorBackend>();
		setStatus(QStringLiteral("Ready (Gemini Vision OCR + translation)"));
		return true;
	}

	if (backend_id_ == QStringLiteral("offline"))
	{
		const QString model_dir = nllb_model_path_.trimmed();
		if (model_dir.isEmpty())
		{
			backend_ = std::make_shared<trans::NullTranslatorBackend>();
			setStatus(QStringLiteral("Set the offline NLLB model directory in translator settings"));
			return false;
		}
		trans::NllbConfig nllb;
		nllb.model_dir = model_dir.toStdString();
		nllb.sentencepiece_model = QDir(model_dir)
			.filePath(QStringLiteral("sentencepiece.bpe.model")).toStdString();
		// "auto" lets the backend pick the FLORES token from each text's script.
		const trans::LanguageInfo *source = trans::findLanguage(source_language_.toStdString());
		nllb.source_language = source ? source->nllb : trans::kAutoLanguage;
		const trans::LanguageInfo *target = trans::findLanguage(target_language_.toStdString());
		if (!target)
		{
			backend_ = std::make_shared<trans::NullTranslatorBackend>();
			setStatus(QStringLiteral("Unknown target language: %1").arg(target_language_));
			return false;
		}
		nllb.target_language = target->nllb;
		nllb.intra_threads = 2;
		nllb.beam_size = 2;
		std::string nllb_error;
		backend_ = trans::createNllbBackend(nllb, &nllb_error);
		if (!backend_)
		{
			backend_ = std::make_shared<trans::NullTranslatorBackend>();
			setStatus(QStringLiteral("Offline NLLB failed to load: %1")
				.arg(QString::fromStdString(nllb_error)));
			return false;
		}
		setStatus(QStringLiteral("Ready (offline NLLB)"));
		return true;
	}

	if (backend_id_ == QStringLiteral("opencode-go") || backend_id_ == QStringLiteral("openai"))
	{
		CloudBackendOptions openai_options;
		openai_options.provider = backend_id_;
		openai_options.api_key = apiKey(backend_id_);
		openai_options.model = model(backend_id_);
		const QString base_url = baseUrl(backend_id_);
		if (!base_url.isEmpty())
			openai_options.openai_base_url = QUrl(base_url);
		const QString problem = CloudTranslatorBackend::validateOptions(openai_options);
		if (!problem.isEmpty())
		{
			backend_ = std::make_shared<trans::NullTranslatorBackend>();
			setStatus(problem);
			return false;
		}
		cloud_backend_ = std::make_shared<CloudTranslatorBackend>(std::move(openai_options));
		backend_ = cloud_backend_;
		setStatus(QStringLiteral("Ready (%1)").arg(backend_id_));
		return true;
	}

	const QString key = apiKey(backend_id_);
	if (key.isEmpty() && backend_id_ != QStringLiteral("google"))
	{
		backend_ = std::make_shared<trans::NullTranslatorBackend>();
		setStatus(QStringLiteral("Add a %1 API key in translator settings").arg(backend_id_));
		return false;
	}

	QSettings settings;
	const QString model = settings.value(QStringLiteral("translator/gemini_model"),
		QStringLiteral("gemini-2.5-flash")).toString();
	CloudBackendOptions options;
	options.provider = backend_id_;
	options.api_key = key;
	options.model = model;
	cloud_backend_ = std::make_shared<CloudTranslatorBackend>(std::move(options));
	backend_ = cloud_backend_;
	setStatus(QStringLiteral("Ready (%1)").arg(backend_id_));
	return true;
}

bool TranslatorManager::ensurePipeline(const trans::Rect &roi, QString *error)
{
	if (!pipeline_)
	{
		if (error)
			*error = QStringLiteral("pipeline is not initialized");
		return false;
	}
	if (pipeline_->running())
		return true;
	if (!backend_)
	{
		if (error)
			*error = QStringLiteral("no translation backend configured");
		return false;
	}

	const bool cloud_ocr = ocr_provider_ == QStringLiteral("google-vision") ||
		ocr_provider_ == QStringLiteral("gemini-vision") ||
		ocr_provider_ == QStringLiteral("ocrspace");
	const bool screen_ai = ocr_provider_ == QStringLiteral("chromescreenai");
	if (cloud_ocr)
		ocr_ = std::make_shared<CloudOcrEngine>();
	else if (screen_ai)
		ocr_ = std::make_shared<ScreenAiEngine>();
	else
		ocr_ = trans::createOnnxOcrEngine();
	if (!ocr_)
	{
		if (error)
			*error = QStringLiteral("OCR backend not available; rebuild with ONNX Runtime");
		return false;
	}

	QString det;
	QString rec;
	QString dict;
	if (!cloud_ocr && !screen_ai)
	{
		if (ocr_provider_ == QStringLiteral("rapidocr"))
		{
			det = assetPath(QStringLiteral("models/rapidocr/ch_PP-OCRv5_mobile_det.onnx"));
			rec = assetPath(QStringLiteral("models/rapidocr/ch_rec.onnx"));
			dict = assetPath(QStringLiteral("models/rapidocr/ch_dict.txt"));
		}
		else
		{
			det = assetPath(QStringLiteral("models/ch_PP-OCRv3_det.onnx"));
			rec = assetPath(QStringLiteral("models/japan_PP-OCRv3_rec.onnx"));
			dict = assetPath(QStringLiteral("models/japan_dict.txt"));
		}
		if (det.isEmpty() || rec.isEmpty() || dict.isEmpty())
		{
			if (error)
				*error = QStringLiteral("OCR model files for %1 not found; run scripts/translator/fetch-assets.sh")
					.arg(ocr_provider_);
			return false;
		}
	}

	trans::PipelineConfig config;
	config.frame.roi = roi;
	config.frame.sample_interval_ms = scan_interval_ms_;
	config.frame.stable_ms = stable_ms_;
	config.frame.still_changed_ratio = 0.002;
	config.frame.still_mean_abs_delta = 1.0;
	config.frame.pixel_delta_threshold = 14;
	config.frame.min_stddev = 2.0;
	config.frame.diff_max_width = 640;
	config.manual_only = !live_translation_.load();
	// A cloud OCR read is a network call; a fallback read every 1.5 s would hit rate limits.
	config.live_fallback = !cloud_ocr;
	if (cloud_ocr)
	{
		config.ocr.cloud_provider = ocr_provider_.toStdString();
		config.ocr.cloud_api_key = ocr_api_key_.toStdString();
		// An unknown or "auto" value leaves the cloud OCR provider's own default in force.
		const trans::LanguageInfo *source = trans::findLanguage(source_language_.toStdString());
		config.ocr.cloud_language = source ? source->iso3 : trans::kAutoLanguage;
		config.ocr.cloud_target_language = targetLanguageName().toStdString();
	}
	else if (screen_ai)
	{
		const QString assets = assetPath(QStringLiteral("models/screenai/resources"));
		if (assets.isEmpty())
		{
			if (error)
				*error = QStringLiteral("Chrome Screen AI assets missing; run scripts/translator/fetch-screenai.sh");
			return false;
		}
		config.ocr.screenai_model_dir = assets.toStdString();
	}
	else
	{
		config.ocr.detection_model = det.toStdString();
		config.ocr.recognition_model = rec.toStdString();
		config.ocr.dictionary = dict.toStdString();
	}
	config.ocr.threads = 2;
	config.ocr.detection_limit_side = 960;
	config.ocr.try_vertical = true;
	config.ocr.merge_vertical = true;
	config.prompt.source_language = sourceLanguageName().toStdString();
	config.prompt.target_language = targetLanguageName().toStdString();
	config.preprocess = ParsePreprocess(preprocess_);
	config.context_pairs = 3;
	config.backlog_limit = kBacklogLimit;

	const QString affinity = QSettings().value(QStringLiteral("translator/affinity"),
#ifdef Q_OS_LINUX
		QStringLiteral("2,3")
#else
		QString()
#endif
	).toString();
	for (const QString &core : affinity.split(',', Qt::SkipEmptyParts))
	{
		bool ok = false;
		const int value = core.trimmed().toInt(&ok);
		if (ok)
			config.worker_cpu_affinity.push_back(value);
	}

	trans::PipelineCallbacks callbacks;
	callbacks.onOcr = [this](const std::string &text, float confidence) {
		if (!alive_.load())
			return;
		const QString source = QString::fromStdString(text);
		QMetaObject::invokeMethod(this, [this, source, confidence]() {
			source_text_ = source;
			emit sourceTextChanged();
			setStatus(QStringLiteral("OCR %1%").arg(QString::number(confidence * 100.0f, 'f', 0)));
		}, Qt::QueuedConnection);
	};
	callbacks.onTranslation = [this](const trans::TranslationItem &item) {
		if (!alive_.load())
			return;
		QMetaObject::invokeMethod(this, [this, item]() {
			processTranslation(item);
		}, Qt::QueuedConnection);
	};
	callbacks.onError = [this](const std::string &message) {
		if (!alive_.load())
			return;
		const QString error = QString::fromStdString(message);
		QMetaObject::invokeMethod(this, [this, error]() {
			setStatus(QStringLiteral("Error: %1").arg(error));
			emit errorOccurred(error);
		}, Qt::QueuedConnection);
	};
	callbacks.onState = [this](const std::string &state) {
		if (!alive_.load())
			return;
		const QString value = QString::fromStdString(state);
		QMetaObject::invokeMethod(this, [this, value]() {
			if (value == QStringLiteral("duplicate"))
				setStatus(QStringLiteral("Duplicate line skipped"));
			else if (value == QStringLiteral("no-text"))
				setStatus(QStringLiteral("No text in ROI"));
			else if (value == QStringLiteral("noise"))
				setStatus(QStringLiteral("Ignored non-dialogue text"));
			else if (value == QStringLiteral("unsettled"))
				setStatus(QStringLiteral("Live: waiting for the text to settle"));
			else if (value == QStringLiteral("fallback"))
				setStatus(QStringLiteral("Live: reading a moving area"));
		}, Qt::QueuedConnection);
	};

	std::string start_error;
	if (!pipeline_->start(config, ocr_, backend_, std::move(callbacks), &start_error))
	{
		if (error)
			*error = QString::fromStdString(start_error);
		return false;
	}
	return true;
}

void TranslatorManager::prepare()
{
	if (!alive_.load() || !enabled_.load())
		return;

	const int frame_width = frame_width_.load() > 0 ? frame_width_.load() : 1920;
	const int frame_height = frame_height_.load() > 0 ? frame_height_.load() : 1080;
	trans::Rect roi;
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		roi = pixelRoi(frame_width, frame_height);
	}

	std::lock_guard<std::mutex> lock(pipeline_mutex_);
	if (prepared_.load() && pipeline_ && pipeline_->running())
		return;

	ensureDictionary();
	if (!ensureBackend())
	{
		prepared_.store(false);
		emit preparedChanged();
		return;
	}

	QString error;
	if (!ensurePipeline(roi, &error))
	{
		prepared_.store(false);
		setStatus(error.isEmpty() ? QStringLiteral("Translator failed to start") : error);
		emit preparedChanged();
		return;
	}

	prepared_.store(true);
	emit preparedChanged();
	setStatus(QStringLiteral("Translator ready (%1)").arg(backend_id_));
}

void TranslatorManager::shutdown()
{
	std::lock_guard<std::mutex> lock(pipeline_mutex_);
	if (pipeline_)
		pipeline_->stop();
	if (prepared_.load())
	{
		prepared_.store(false);
		emit preparedChanged();
	}
}

void TranslatorManager::restartPipeline()
{
	prepared_.store(false);
	shutdown();
	prepare();
}

void TranslatorManager::manualTranslate()
{
	if (!enabled_.load())
	{
		setStatus(QStringLiteral("Enable the translator first"));
		return;
	}
	if (!prepared_.load())
		prepare();
	if (!prepared_.load())
		return;
	manual_requested_.store(true);
	last_tap_ms_.store(0);
	setStatus(QStringLiteral("Translating current frame..."));
}

void TranslatorManager::toggleOverlay()
{
	setOverlayVisible(!overlay_visible_);
}

void TranslatorManager::toggleBacklog()
{
	setBacklogVisible(!backlog_visible_);
}

void TranslatorManager::setRoiNormalized(qreal x, qreal y, qreal width, qreal height)
{
	x = std::clamp(clampUnit(x), 0.0, 0.95);
	y = std::clamp(clampUnit(y), 0.0, 0.95);
	width = std::clamp(width, 0.05, std::max(0.05, 1.0 - x));
	height = std::clamp(height, 0.05, std::max(0.05, 1.0 - y));
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		roi_x_ = x;
		roi_y_ = y;
		roi_w_ = width;
		roi_h_ = height;
		saveRoi();
	}
	emit roiChanged();

	const int frame_width = frame_width_.load();
	const int frame_height = frame_height_.load();
	if (prepared_.load() && frame_width > 0 && frame_height > 0)
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		std::lock_guard<std::mutex> lock(pipeline_mutex_);
		if (pipeline_)
			pipeline_->setRoi(pixelRoi(frame_width, frame_height));
	}
}

void TranslatorManager::savePreset(const QString &name)
{
	const QString trimmed = name.trimmed();
	if (trimmed.isEmpty())
		return;
	preset_name_ = trimmed;
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		saveRoi();
	}
	emit presetNameChanged();
	setStatus(QStringLiteral("Saved ROI preset '%1'").arg(preset_name_));
}

void TranslatorManager::loadPreset(const QString &name)
{
	QSettings settings;
	const QString prefix = QStringLiteral("translator/preset/") + name;
	if (!settings.contains(prefix + QStringLiteral("/x")))
	{
		setStatus(QStringLiteral("No ROI preset named '%1'").arg(name));
		return;
	}
	preset_name_ = name;
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		roi_x_ = settings.value(prefix + QStringLiteral("/x"), roi_x_).toDouble();
		roi_y_ = settings.value(prefix + QStringLiteral("/y"), roi_y_).toDouble();
		roi_w_ = settings.value(prefix + QStringLiteral("/w"), roi_w_).toDouble();
		roi_h_ = settings.value(prefix + QStringLiteral("/h"), roi_h_).toDouble();
	}
	settings.setValue(QStringLiteral("translator/preset"), preset_name_);
	emit presetNameChanged();
	emit roiChanged();

	const int frame_width = frame_width_.load();
	const int frame_height = frame_height_.load();
	if (prepared_.load() && frame_width > 0 && frame_height > 0)
	{
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		std::lock_guard<std::mutex> lock(pipeline_mutex_);
		if (pipeline_)
			pipeline_->setRoi(pixelRoi(frame_width, frame_height));
	}
	setStatus(QStringLiteral("Loaded ROI preset '%1'").arg(name));
}

QStringList TranslatorManager::presetNames() const
{
	QSettings settings;
	QStringList names = settings.value(QStringLiteral("translator/preset_names")).toStringList();
	if (!names.contains(QStringLiteral("default")))
		names.prepend(QStringLiteral("default"));
	names.removeDuplicates();
	return names;
}

void TranslatorManager::submitFrame(const AVFrame *frame)
{
	if (!alive_.load() || !enabled_.load() || !prepared_.load() || frame == nullptr)
		return;
	if (roi_selection_active_.load())
		return;

	const int64_t now = QDateTime::currentMSecsSinceEpoch();
	const bool manual = manual_requested_.exchange(false);
	const int64_t last = last_tap_ms_.load();
	if (!manual && last > 0 && now - last < kTapIntervalMs)
		return;
	last_tap_ms_.store(now);

	const AVFrame *source = frame;
	AVFrame *software = nullptr;
	if (frame->hw_frames_ctx)
	{
		software = av_frame_alloc();
		if (!software)
			return;
		if (av_hwframe_transfer_data(software, frame, 0) < 0)
		{
			av_frame_free(&software);
			return;
		}
		av_frame_copy_props(software, frame);
		source = software;
	}

	trans::FrameView view;
	trans::PixelFormat format;
	if (!ToTranslatorFormat(source->format, format) || source->width <= 0 || source->height <= 0)
	{
		av_frame_free(&software);
		if (now - last > 1000)
		{
			const QString format_name = QString::fromUtf8(
				av_get_pix_fmt_name(static_cast<AVPixelFormat>(source->format)));
			QMetaObject::invokeMethod(this, [this, format_name]() {
				setStatus(QStringLiteral("Unsupported video format for OCR: %1").arg(format_name));
			}, Qt::QueuedConnection);
		}
		return;
	}

	view.data[0] = source->data[0];
	view.data[1] = source->data[1];
	view.data[2] = source->data[2];
	view.stride[0] = source->linesize[0];
	view.stride[1] = source->linesize[1];
	view.stride[2] = source->linesize[2];
	view.width = source->width;
	view.height = source->height;
	view.format = format;

	if (frame_width_.load() != source->width || frame_height_.load() != source->height)
	{
		frame_width_.store(source->width);
		frame_height_.store(source->height);
		std::lock_guard<std::mutex> roi_lock(roi_mutex_);
		std::lock_guard<std::mutex> pipeline_lock(pipeline_mutex_);
		if (pipeline_)
			pipeline_->setRoi(pixelRoi(source->width, source->height));
	}

	{
		std::lock_guard<std::mutex> lock(pipeline_mutex_);
		if (!pipeline_ || !pipeline_->running())
		{
			av_frame_free(&software);
			return;
		}
		if (manual)
			pipeline_->manualTrigger();
		pipeline_->submitFrame(view, now);
	}

	av_frame_free(&software);
}

void TranslatorManager::onSessionEnded()
{
	std::lock_guard<std::mutex> lock(pipeline_mutex_);
	if (pipeline_)
		pipeline_->stop();
	prepared_.store(false);
	source_text_.clear();
	overlay_text_.clear();
	overlay_regions_.clear();
	last_overlay_batch_ = 0;
	emit sourceTextChanged();
	emit overlayTextChanged();
	emit overlayRegionsChanged();
	emit preparedChanged();
	setStatus(QStringLiteral("Session ended"));
}

void TranslatorManager::processTranslation(const trans::TranslationItem &item)
{
	overlay_text_ = QString::fromStdString(item.translated_text);
	source_text_ = QString::fromStdString(item.source_text);
	if (item.batch_id != last_overlay_batch_)
	{
		last_overlay_batch_ = item.batch_id;
		overlay_regions_.clear();
	}

	double roi_x = 0.0;
	double roi_y = 0.0;
	double roi_w = 1.0;
	double roi_h = 1.0;
	{
		std::lock_guard<std::mutex> lock(roi_mutex_);
		roi_x = roi_x_;
		roi_y = roi_y_;
		roi_w = roi_w_;
		roi_h = roi_h_;
	}
	const translator::OverlayRect mapped = translator::mapBoxToViewport(item.source_box,
		item.source_width, item.source_height, roi_x, roi_y, roi_w, roi_h);
	const double x = mapped.x;
	const double y = mapped.y;
	const double w = mapped.width;
	const double h = mapped.height;
	QVariantMap region;
	region.insert(QStringLiteral("x"), x);
	region.insert(QStringLiteral("y"), y);
	region.insert(QStringLiteral("width"), w);
	region.insert(QStringLiteral("height"), h);
	region.insert(QStringLiteral("source"), QString::fromStdString(item.source_text));
	region.insert(QStringLiteral("translation"), QString::fromStdString(item.translated_text));
	overlay_regions_.append(region);
	while (overlay_regions_.size() > 8)
		overlay_regions_.removeFirst();

	std::vector<translator::OverlayRect> rects;
	rects.reserve(overlay_regions_.size());
	for (const QVariant &value : overlay_regions_)
	{
		const QVariantMap map = value.toMap();
		rects.push_back({map.value(QStringLiteral("x")).toDouble(),
			map.value(QStringLiteral("y")).toDouble(),
			map.value(QStringLiteral("width")).toDouble(),
			map.value(QStringLiteral("height")).toDouble()});
	}
	translator::resolveOverlayOverlaps(rects);
	for (int index = 0; index < overlay_regions_.size(); ++index)
	{
		QVariantMap map = overlay_regions_[index].toMap();
		map.insert(QStringLiteral("y"), rects[index].y);
		overlay_regions_[index] = map;
	}

	appendBacklog(item);
	emit overlayTextChanged();
	emit sourceTextChanged();
	emit overlayRegionsChanged();
	setStatus(item.from_cache ? QStringLiteral("Translation from cache") : QStringLiteral("Translated"));
}

void TranslatorManager::appendBacklog(const trans::TranslationItem &item)
{
	QVariantMap entry;
	entry.insert(QStringLiteral("source"), QString::fromStdString(item.source_text));
	entry.insert(QStringLiteral("translation"), QString::fromStdString(item.translated_text));
	entry.insert(QStringLiteral("confidence"), item.ocr_confidence);
	entry.insert(QStringLiteral("timestamp"), static_cast<qlonglong>(item.translated_timestamp_ms));
	entry.insert(QStringLiteral("cached"), item.from_cache);
	backlog_.append(entry);
	while (backlog_.size() > kBacklogLimit)
		backlog_.removeFirst();
	emit backlogChanged();
}

void TranslatorManager::clearBacklog()
{
	backlog_.clear();
	emit backlogChanged();
}

void TranslatorManager::clearDictionaryLookup()
{
	dictionary_entries_.clear();
	dictionary_word_.clear();
	emit dictionaryEntriesChanged();
}

QVariantList TranslatorManager::entriesToVariant(const std::vector<trans::DictEntry> &entries) const
{
	QVariantList result;
	for (const trans::DictEntry &entry : entries)
	{
		QVariantMap map;
		map.insert(QStringLiteral("surface"), QString::fromStdString(entry.surface));
		map.insert(QStringLiteral("reading"), QString::fromStdString(entry.reading));
		map.insert(QStringLiteral("common"), entry.common);
		QVariantList glosses;
		for (const trans::DictGloss &gloss : entry.glosses)
		{
			QVariantMap gloss_map;
			gloss_map.insert(QStringLiteral("pos"), QString::fromStdString(gloss.part_of_speech));
			gloss_map.insert(QStringLiteral("text"), QString::fromStdString(gloss.text));
			gloss_map.insert(QStringLiteral("language"), QString::fromStdString(gloss.language));
			glosses.append(gloss_map);
		}
		map.insert(QStringLiteral("glosses"), glosses);
		result.append(map);
	}
	return result;
}

void TranslatorManager::lookupAt(const QString &text, int cursor_position)
{
	ensureDictionary();
	if (!dictionary_ || !dictionary_ready_)
		return;
	const int position = std::clamp(cursor_position, 0, static_cast<int>(text.size()));
	const QByteArray prefix = text.left(position).toUtf8();
	const QByteArray encoded = text.toUtf8();
	const std::vector<trans::DictEntry> entries = dictionary_->lookupAt(
		std::string(encoded.constData(), static_cast<size_t>(encoded.size())),
		static_cast<size_t>(prefix.size()));
	setDictionaryLookup(entries, text.mid(position, 1));
}

void TranslatorManager::lookupWord(const QString &word)
{
	ensureDictionary();
	if (!dictionary_ || !dictionary_ready_)
		return;
	const trans::DictResult exact = dictionary_->lookupExact(word.toStdString());
	std::vector<trans::DictEntry> entries = exact.entries;
	if (entries.empty())
		entries = dictionary_->lookupAt(word.toStdString(), 0);
	setDictionaryLookup(entries, word);
}

QString TranslatorManager::apiKey(const QString &backend_id) const
{
	QSettings settings;
	return settings.value(QStringLiteral("translator/api_key/") + backend_id).toString();
}

void TranslatorManager::setApiKey(const QString &backend_id, const QString &key)
{
	QSettings settings;
	settings.setValue(QStringLiteral("translator/api_key/") + backend_id, key.trimmed());
	settings.sync();
}

QString TranslatorManager::baseUrl(const QString &backend_id) const
{
	QSettings settings;
	return settings.value(QStringLiteral("translator/base_url/") + backend_id).toString();
}

void TranslatorManager::setBaseUrl(const QString &backend_id, const QString &url)
{
	QSettings settings;
	settings.setValue(QStringLiteral("translator/base_url/") + backend_id, url.trimmed());
	settings.sync();
}

QString TranslatorManager::model(const QString &backend_id) const
{
	// A flash-class chat-completions model from OpenCode's live /models list; subtitles
	// need low latency. Other providers have no default.
	const QString fallback = backend_id == QStringLiteral("opencode-go")
		? QStringLiteral("glm-5.3-flash") : QString();
	QSettings settings;
	return settings.value(QStringLiteral("translator/model/") + backend_id, fallback).toString();
}

void TranslatorManager::setModel(const QString &backend_id, const QString &model_name)
{
	QSettings settings;
	settings.setValue(QStringLiteral("translator/model/") + backend_id, model_name.trimmed());
	settings.sync();
}

void TranslatorManager::applySettings()
{
	if (prepared_.load())
		restartPipeline();
	else
		prepare();
}

void TranslatorManager::setNllbModelPath(const QString &path)
{
	if (nllb_model_path_ == path)
		return;
	nllb_model_path_ = path.trimmed();
	QSettings().setValue(QStringLiteral("translator/nllb_model"), nllb_model_path_);
	emit nllbModelPathChanged();
}

void TranslatorManager::setPreprocess(const QString &mode)
{
	if (preprocess_ == mode)
		return;
	preprocess_ = mode;
	QSettings().setValue(QStringLiteral("translator/preprocess"), preprocess_);
	emit preprocessChanged();
}

void TranslatorManager::setDictionaryLookup(const std::vector<trans::DictEntry> &entries,
	const QString &fallback_word)
{
	dictionary_entries_ = entriesToVariant(entries);
	dictionary_word_ = entries.empty()
		? fallback_word
		: QString::fromStdString(entries.front().surface);
	emit dictionaryEntriesChanged();
	if (entries.empty())
		setStatus(QStringLiteral("No dictionary entry for '%1'").arg(fallback_word));
}
