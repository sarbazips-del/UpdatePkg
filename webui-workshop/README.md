# کارگاه تحلیل مرورگری Onix Hub — آپلود ناقص (src/ موجود نیست)

این پوشه اسکلت پروژه‌ی React + Vite + Tailwind نشست موازی (DeepSeek cloud) است که کاربر در
2026-12-30 پیوست کرد: `index.html` (با عنوان «کارگاه مهندسی معکوس Onix Hub v18»)، `package.json`،
`package-lock.json`، `tsconfig.json` و `vite.config.ts` (با `vite-plugin-singlefile`).

**پوشه‌ی `src/` آپلود نشده است** (`main.tsx`، `App.tsx`، `lib/binary.ts`، `data/`، `views/`، `components/`).
بدون آن `npm run build` ممکن نیست؛ این اسکلت فعلاً فقط برای بایگانی شواهد نگه داشته شده و بخشی از
محصول (GUI پیلود) نیست. برای تکمیل، پوشه‌ی `src/` پروژه‌ی کارگاه را پیوست کنید؛ آن‌وقت خروجی
تک‌فایلی آن را می‌توان کنار `webui/index.html` بررسی و در صورت سازگاری API یکپارچه کرد.

گزارش نشست موازی: `../docs/external/REVERSE_ENGINEERING_REPORT-deepseek.md`
