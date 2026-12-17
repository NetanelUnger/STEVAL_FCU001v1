# STEVAL-FCU001V1 · DRNTEST

[![Azure Static Web Apps CI/CD](https://github.com/NetanelUnger/STEVAL_FCU001v1/actions/workflows/azure-static-web-apps.yml/badge.svg)](https://github.com/NetanelUnger/STEVAL_FCU001v1/actions/workflows/azure-static-web-apps.yml)

פאנל Web Bluetooth וקושחה ניסיונית ל־STM32F401. הפאנל מציג חיישנים, מפת מנועים, שלט ותרגול ללא יציאות, כיול, ניסוי PID ועדכון OTA בשני אזורי זיכרון.

| רכיב | נקודת התחלה |
| --- | --- |
| אתר | [FCU-Panel](FCU-Panel/) · [מדריך למשתמש](FCU-Panel/README.md) |
| Wiki למפתחים ולסוכנים | [BLE.md](FCU-Panel/BLE.md) · שירותי GATT, מאפיינים, מבני הודעות, קודי שגיאה ווקטורי בדיקה |
| קושחה | [Firmware/Bench](Firmware/Bench/) · [בנייה, בדיקות ושחזור](Firmware/Bench/README.md) |
| דרייברים של ST | [ST_Drone_FCU_F401](https://github.com/STMicroelectronics-CentralLabs/ST_Drone_FCU_F401/tree/f6e3e75629b122fdd82df3de7510e28f05534948) כתת־מאגר בגרסה קבועה |
| פריסה | [GitHub Actions](.github/workflows/azure-static-web-apps.yml) · Azure Static Web Apps |

## הפעלה מקומית

```sh
git clone --recurse-submodules https://github.com/NetanelUnger/STEVAL_FCU001v1.git
cd STEVAL_FCU001v1
node FCU-Panel/server.cjs
```

ב־Windows אפשר להפעיל גם את `START_FCU.cmd`. פתח את [הפאנל המקומי](http://127.0.0.1:8787/), את [מדריך ה־BLE](http://127.0.0.1:8787/?view=guide) או את [מפת המנועים](http://127.0.0.1:8787/?view=wiki). מצב הדגמה פועל ללא בקר. לחיבור פיזי בחר DRNTEST בדפדפן תומך [Web Bluetooth](https://developer.mozilla.org/en-US/docs/Web/API/Web_Bluetooth_API).

## פיתוח ובדיקות

השתמש ב־Node.js 22.13 ומעלה. אם המאגר כבר קיים, הרץ `git submodule update --init` בשורש. להרצת הפאנל המקומי די ב־Node.js. לבנייה ולבדיקות הרץ מתוך `FCU-Panel` את הפקודות הבאות.

```sh
npm ci --ignore-scripts
npm test
npm run build
```

`dist/` מכילה את מקורות האתר שמשרת השרת המקומי. `build/` נוצרת לפריסה בלבד. אחרי עריכת `BLE.md` הרץ `npm run docs` ושמור את `dist/index.html` יחד איתו. הבנייה נכשלת אם העזרה אינה מעודכנת. בדיקות האתר משתמשות במפתחות דמה. להוראות בדיקות הקושחה ראה [מדריך הקושחה](Firmware/Bench/README.md).

## פריסה ל־Azure Static Web Apps

1. בחר משאב Azure Static Web Apps וקבל את [אסימון הפריסה של האתר](https://learn.microsoft.com/en-us/azure/static-web-apps/deployment-token-management). שמור אותו ב־[Actions secrets של המאגר](https://github.com/NetanelUnger/STEVAL_FCU001v1/settings/secrets/actions) בשם `AZURE_STATIC_WEB_APPS_API_TOKEN`.
2. בחר [Run workflow](https://github.com/NetanelUnger/STEVAL_FCU001v1/actions/workflows/azure-static-web-apps.yml) על `main`. שינוי באתר בענף זה מפעיל בנייה ופריסה אוטומטיות. ב־PR מאותו מאגר נוצר אתר תצוגה מקדימה עד לסגירה. ב־PR מ־fork רצות רק בדיקות ובנייה.
3. ה־Action מעביר ל־Azure רק את `FCU-Panel/build/` באמצעות [פריסת תוצר מוכן](https://learn.microsoft.com/en-us/azure/static-web-apps/build-configuration). ללא אסימון, תוצר בשם `fcu-panel` זמין ב־Actions והפריסה מדולגת. שינוי קושחה בלבד אינו מפעיל פריסת אתר.

## מפתחות פרטיים

- קבצים ב־`Firmware/Bench/private/`, קובצי צריבה, גיבויי Flash ותוצרי OTA נשמרים מחוץ ל־Git. אל תכניס אותם ל־Actions או לתיקיית האתר. גבה אותם בנפרד. שכפול המאגר אינו משחזר את מפתחות הבקר.
- בשרת המקומי החתימה מתבצעת ב־Node.js. באתר הסטטי בחר לפני חיבור BLE את `bench.key` לשליטה או את `ota.key` והחבילות המתאימות לעדכון. הקוד משתמש ב־[Web Crypto](https://developer.mozilla.org/en-US/docs/Web/API/SubtleCrypto/importKey) בזיכרון הלשונית. בחר קבצים רק באתר שאת הקוד שלו בדקת ואתה סומך עליו. אפשר לנקות אותם אחרי הניתוק או לרענן את הדף.
- סוד הפריסה של Azure נפרד לחלוטין ממפתחות הבקר. אין צורך במפתחות כדי לקרוא חיישנים, לעיין במדריך או להשתמש בהדגמה.
