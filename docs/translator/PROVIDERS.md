# OCR และ Translation providers

chiaki-ngx รองรับทั้ง OCR ในเครื่องและ cloud ตามแนวทางของ
[Decky-Translator](https://github.com/cat-in-a-box/Decky-Translator)

## OCR

| Provider | ประเภท | สถานะ | ต้องมี |
| --- | --- | --- | --- |
| PaddleOCR PP-OCRv3 (Japan rec) | on-device ONNX | ค่าเริ่มต้น, ทดสอบแล้ว | models ใน `assets/models/` |
| RapidOCR PP-OCRv5 | on-device ONNX | เลือกได้ใน Settings → OCR | `scripts/translator/fetch-rapidocr.sh` |
| Google Cloud Vision | cloud | เพิ่มแล้ว (mock test) | API key + Vision API |
| OCR.space | cloud | เพิ่มแล้ว (mock test) | ฟรี/คีย์ (`helloworld`) |
| Gemini Vision | cloud (OCR + แปลรวม) | เพิ่มแล้ว (mock test) | API key |
| Chrome Screen AI | on-device | เพิ่มแล้ว (Linux x86_64; assets ฝังใน AppImage v0.2.7+) | `scripts/translator/fetch-screenai.sh` (~123 MB) |

RapidOCR ใช้ PP-OCRv5 mobile det + `ch_rec.onnx` + `ch_dict.txt`
(~21 MB) ซึ่งอ่านภาษาญี่ปุ่นได้จากชุดอักขระ CJK ผสมอังกฤษ
เลือกได้ที่ช่อง **OCR** ใน overlay โดยไม่ต้อง build ใหม่

## Translation

| Provider | ประเภท | สถานะ | ต้องมี |
| --- | --- | --- | --- |
| Gemini Flash | cloud | มีแล้ว | API key |
| Google Translate (free) | cloud | เพิ่มแล้ว | เน็ต (ไม่ต้องใช้ key) |
| Google Cloud Translation | cloud | เพิ่มแล้ว | API key + Cloud Translation API |
| DeepL | cloud | มีแล้ว | API key |
| OpenAI-compatible / OpenCode Go | cloud | มีแล้ว | API key / base URL |
| NLLB-200 + CTranslate2 | on-device | มีแล้ว (build แยก) | โมเดล ~600 MB |
| Gemini Vision | cloud (รวม OCR) | เพิ่มแล้ว | API key |

### Google Translate (free)

ใช้ endpoint เดียวกับเว็บ Google Translate:
`translate.googleapis.com/translate_a/single` — ไม่ต้องมี API key
แต่เป็น unofficial endpoint และอาจถูก rate-limit

### Google Cloud Translation

ใช้ `translation.googleapis.com/language/translate/v2` พร้อม API key
ต้องเปิด Cloud Translation API และตั้ง billing ใน Google Cloud project

## การตั้งค่า

1. เปิด overlay → **訳**
2. เลือก **OCR**: PaddleOCR หรือ RapidOCR
3. เลือก **Backend**: Gemini, Google Translate, Google Cloud, DeepL, OpenCode Go, OpenAI-compatible หรือ Offline NLLB
4. ใส่ API key เฉพาะ provider ที่ต้องใช้
5. กด **Save** แล้ว **Apply**

## ที่ยังไม่ได้ทำ

- ทดสอบ Chrome Screen AI บน Steam Deck เครื่องจริง (ทดสอบ engine ด้วย lib จริงบน Linux แล้ว)
- ทดสอบ provider จริงด้วย API key บน Steam Deck
- release v0.2.4 ที่รวม Chrome Screen AI ยัง build ไม่ได้เพราะ GitHub Actions billing/spending limit
- Gemini Vision ยังใช้ชื่อโมเดล `gemini-2.5-flash` คงที่
- OCR.space rate-limit (10 ครั้ง/10 นาที) ยังไม่ได้ทำ local throttling

## ภาษาปลายทาง

ช่อง **Translate into** ใน overlay เลือกได้ 10 ภาษา: Thai (ค่าเริ่มต้น), English, Japanese, Korean,
Chinese (Simplified), Hungarian, German, French, Spanish, Russian ตารางอยู่ที่เดียวคือ
`translator_core/src/Languages.cpp` (รหัส Google, DeepL, NLLB และชื่อภาษาอังกฤษที่ใส่ใน prompt ของ LLM)
การเพิ่มภาษาคือเพิ่มหนึ่งแถว แล้ว `translator_tests` ตรวจว่ารหัสไม่ซ้ำและครบทุก backend

- ค่าที่เก็บไว้ใน `translator/target` ที่ไม่อยู่ในตาราง (เช่น ค่าจาก build เก่าที่พิมพ์เอง) จะกลับเป็น Thai
- Offline NLLB ใช้รหัส FLORES จากตาราง (เช่น `hun_Latn`) ภาษาที่ไม่รู้จักจะแจ้ง error แทนการแปลเป็นไทยเงียบ ๆ
- **ยังไม่ได้ตรวจกับของจริง:** ฟอนต์ overlay แสดง ő/ű ของฮังการีได้หรือไม่, DeepL ยอมรับ `TH`/`ZH-HANS`
  จริงหรือไม่ (ส่งตามตาราง ผลขึ้นกับ API), คุณภาพของ NLLB และ Google ในแต่ละภาษา

## ภาษาต้นทาง

ช่อง **Translate from** ใน overlay (ค่าเริ่มต้น **Auto-detect**) เลือกได้ Auto หรือหนึ่งใน 10 ภาษาเดียวกับตารางภาษาปลายทาง
เก็บใน `translator/source` ค่าที่ไม่อยู่ในตารางจะกลับเป็น Auto (ไม่ใช่ Thai) และมีผลหลังกด **Apply** เหมือนภาษาปลายทาง

| Backend | เมื่อเป็น Auto |
| --- | --- |
| Google Translate (free / Cloud) | `sl=auto` / ไม่ส่ง `source` |
| DeepL | ไม่ส่ง `source_lang` (ถ้าเลือกภาษาจะส่งรหัสฐาน เช่น `EN`, `ZH` ไม่ใช่ `EN-US`/`ZH-HANS` ซึ่งใช้ได้เฉพาะปลายทาง) |
| Gemini / OpenAI-compatible / OpenCode Go | prompt ไม่ระบุภาษาต้นทาง และบอกให้ตรวจเอง |
| Offline NLLB | NLLB ไม่มี auto ในตัว จึงเดาจากสคริปต์ของข้อความแต่ละบรรทัด (`guessLanguage`): kana หรือ Han → ja, Hangul → ko, ไทย, Cyrillic → ru, ละติน → ดูตัวอักษรเฉพาะ (ő/ű hu, ß/ä/ö/ü de, ñ/¿ es, é/è/ç ฯลฯ fr) ไม่เจอก็ en; ข้อความที่ไม่มีตัวอักษร (ตัวเลขล้วน) ใช้ ja. Han ล้วนถือเป็นญี่ปุ่น ถ้าเป็นจีนให้เลือก Chinese เอง |
| Gemini Vision (OCR) | ไม่ระบุภาษาในคำสั่ง |
| OCR.space | Auto ใช้ `jpn` เหมือนเดิม (ยังไม่ได้ตรวจว่า engine เริ่มต้นรองรับ auto) ถ้าเลือกภาษาจะส่งรหัสของ OCR.space (`chs`, `ger`, `fre`, ...) |

- **OCR ในเครื่องไม่เปลี่ยนตามตัวเลือกนี้** PaddleOCR (Japan rec) และ RapidOCR ยังอ่านได้เท่าที่โมเดลรองรับ (ญี่ปุ่น + ละติน)
  การเลือก Korean/Chinese ไม่ได้ทำให้อ่านฮันกึลหรือจีนได้ ต้องใช้ OCR ที่รองรับภาษานั้น (เช่น cloud)
- Tap-to-define (JMdict) ใช้ได้กับญี่ปุ่นเท่านั้น
- **ยังไม่ได้ตรวจกับของจริง:** รหัส OCR.space ของ `hun`/`tha`/`rus`/`spa`, ว่า DeepL ยอมรับ `source_lang` ที่ส่ง, การเดาภาษาของ NLLB กับข้อความจริงจากเกม
