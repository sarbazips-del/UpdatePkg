# کارگاه تحلیل مرورگری Onix Hub v18

پروژه‌ی React + Vite + Tailwind نشست موازی (DeepSeek cloud) که شواهد استخراج‌شده از فایل‌های
مرجع Release (‏`onix-hub.elf` و ‏`PPSA01959.zip`) را در مرورگر تحلیل و نمایش می‌دهد:
پارسر ELF/ZIP و SHA-256 در `src/lib/binary.ts`، داده‌های تولیدشده در `src/data/`
(`analysis.json` و `api_audit.json` — خروجی `tools/re_analysis.py` و `tools/api_audit.py` روی
باینری‌های واقعی مرجع)، و هفت نما در `src/views/`.

سورس کامل (`src/` و `tools/`) در آپلود دوم کاربر (‏2026-12-30) رسید؛ این پوشه کامل و بیلدپذیر است:

```bash
npm ci            # نصب وابستگی‌ها (registry.npmjs.org)
npm run build     # خروجی تک‌فایلی dist/index.html (vite-plugin-singlefile)
npx tsc --noEmit  # بررسی تایپ
```

این کارگاه یک ابزار تحلیل/مستندسازی مستقل است و بخشی از پیلود محصول نیست (GUI محصول در
`../webui/index.html` است). داده‌های `src/data/` توسط نشست موازی از روی باینری‌های مرجع
تولید شده‌اند؛ وضعیت اعتبارسنجی هر ادعا در `../REVERSE_ENGINEERING_REPORT.md` بخش ۱۹ آمده است.

آزمون‌های همراه پروژه (نیازمند فایل‌های مرجع روی دیسک): `tools/verify_engine.ts` (۲۱ بررسی روی
ELF مرجع) و `tools/verify_zip.ts` (۸ بررسی روی ZIP مرجع) طبق README نشست موازی.

یادداشت اعتبارسنجی اول‌شخص (2026-12-30): پارسر `src/lib/binary.ts` روی ELF بیلد محلی unstripped با
`readelf` کراس‌چک شد؛ باگ دوبارشماری ایمپورت از `.dynsym`+`.symtab` اصلاح شد (ترجیح `.dynsym`).
