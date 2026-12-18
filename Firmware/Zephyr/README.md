# DRNTEST על Zephyr ל־STEVAL-FCU001V1

היעד הוא לוח נוסף מדגם **STEVAL-FCU001V1 עם STM32F401CCU6**, זיכרון Flash של 256 KiB ו־RAM של 64 KiB. אם ה־EVAL החדש מדגם אחר, יש להתאים תחילה את היעד, חלוקת הזיכרון והחיווט. הקוד נבנה ונבדק ללא חומרה. תזמוני האותות ופעולת הרדיו, החיישנים והמנועים על הלוח עדיין דורשים אימות.

## בדיקה ראשונה ללא צריבה

הפקודות כאן מיועדות ל־PowerShell משורש המאגר. בסביבה המקומית `fcu.cmd` מפעיל את `D:\NY_ZAPH\env.cmd` כשאין `ZEPHYR_BASE`. אפשר להגדיר את `FCU_ZEPHYR_ENV` לנתיב של קובץ סביבה אחר או להריץ `python -B Firmware/Zephyr/fcu.py` באותם ארגומנטים מתוך סביבת Zephyr פעילה.

```powershell
.\Firmware\Zephyr\fcu.cmd build
.\Firmware\Zephyr\fcu.cmd test
```

ברירת המחדל היא טלמטריה 1.1. אין בה קוד להפעלת מנועים. היציאות PB6 עד PB9 מוגדרות כנמוכות ותצורתן ננעלת עד איפוס. תוצרי הבנייה נמצאים ב־`Firmware/Zephyr/build/telemetry/zephyr/`. הקובץ `zephyr.hex` מיועד לצריבה, ו־`zephyr.elf` כולל סמלי דיבוג.

בדיקת `test` מריצה את קוד החיישנים, פקודות ה־ACI ותור האירועים בתוך Zephyr ב־QEMU. התקשורת עם החומרה מדומה ב־[test.c](tests/protocol/test.c). הבדיקה מכסה גם כיוון צירים, יחידות, דגימות חסרות, אימות אורך הודעה, אירוע שמגיע בזמן המתנה לתשובה, ניתוק וחריגה מזמן ההמתנה.

## הכנת סביבה חדשה

- נבדק עם Zephyr v4.5.0, SDK 1.0.1, כלי GNU ל־Arm, west 1.5.0, CMake, Ninja ו־Python 3.13. נדרשים המודולים של STM32 ו־CMSIS. לסימולציה נדרש גם QEMU ל־Arm. ראו [הגדרת הלוח ב־Zephyr](https://docs.zephyrproject.org/latest/boards/st/steval_fcu001v1/doc/index.html).
- אתחלו את התלות הקיימת ב־ST עם `git -c core.longpaths=true submodule update --init`. הבנייה משתמשת במקודדי BlueNRG מ־`Official release - 170120`. [רישיון ST](../ST_Drone_FCU_F401/LICENSE).
- לפרופילי OTA משמש קוד SHA-256 של mbedTLS 2.x כמו ב־Bench. ברירת המחדל ב־Windows היא `%USERPROFILE%\STM32Cube\Repository\STM32Cube_FW_F4_V1.28.3\Middlewares\Third_Party\mbedTLS`. במיקום אחר הגדירו `FCU_MBEDTLS` לתיקייה שמכילה את `include` ואת `library`.
- אפשר לבנות ישירות מתוך תיקייה זו עם `west build -b steval_fcu001v1 -d build/telemetry .`. הפקודה `fcu.cmd build` מוסיפה בדיקות של הכתובות, הסמלים ותאימות ה־BIN, ה־HEX וה־ELF.

## חיבור ST-LINK בהמשך

**לפני חיבור או דיבוג הסירו מדחפים ונתקו מנועים והזנה לשינוי החיווט.** השתמשו ב־SWD דרך P8 לפי [UM2311 של ST, טבלה 6](https://www.st.com/resource/en/user_manual/um2311-getting-started-with-the-stevalfcu001v1-flight-controller-unit-evaluation-board-for-mini-drones-stmicroelectronics.pdf#page=8) ו[הנחיות החיבור והגיבוי](../Bench/README.md). אין לחבר מתח הזנה מהצורב ללוח שמוזן בנפרד. עצירת המעבד בדיבאגר משבשת את לולאות הזמן וההגנות.

1. חברו רק את לוח הבדיקה החדש והמתכנת המתאים. כדי לזהות ולגבות את היעד לפני כתיבה הריצו `python -B Firmware/Bench/backup.py` עם STM32CubeProgrammer זמין. ודאו מזהה `0x423`, זיכרון 256 KiB ושתי קריאות זהות. במקרה של שגיאה או תוכן לא מזוהה, עצרו ובדקו את הגיבוי.
2. רק כשמוכנים להחליף את קוד האתחול בלוח החדש, הריצו את פקודת הצריבה. צריבת פרופיל עצמאי תחליף גם מנהל OTA קיים.
3. הפעילו את הדיבאגר עם אותו פרופיל. הפקודה `debug` מפעילה `west attach` עם OpenOCD ו־GDB. הגדרת הלוח עשויה לאפס ולעצור את היעד בחיבור. הפקודה אינה מבצעת `load`.

```powershell
.\Firmware\Zephyr\fcu.cmd flash telemetry
.\Firmware\Zephyr\fcu.cmd debug telemetry
```

פקודות שימושיות ב־GDB

```gdb
break main
monitor reset halt
continue
break radio_poll
continue
print fcu_status
disable breakpoints
continue
```

לאחר כמה שניות עצרו עם Ctrl+C ובדקו שוב `print fcu_status`. הערך `stage` מציין את שלב האתחול.

| ערך | מה לבדוק |
| --- | --- |
| 1 | נוריות ובפרופיל OTA גם חתימת היישום וסימון האתחול |
| 2 | נעילת PB6 עד PB9 והגדרת TIM4 בפרופילי הבקרה |
| 3 | ADC, מד התאוצה, הג׳יירו והמגנטומטר |
| 4 | אתחול BlueNRG ושירותי GATT, ואז הגדרת מד הלחץ |
| 5 | לולאה פעילה. בדקו שהמונים `ticks`, `loops` ו־`imu_samples` מתקדמים |
| 6 | תקלה בתעבורת הרדיו. בדקו את `last_opcode` ואת `radio_errors` |

גם ללא חיבור BLE אפשר לקרוא את `accel_mg`, `gyro_deci_dps`, `mag_mgauss`, `pressure_pa`, `temperature_deci_c` ו־`battery`. דגימות התנועה הן בצירי הלוח לפני יישור וכיול. המתח משוער באלפיות של 4.2 וולט. אפס מציין גם כשל דגימה. בדקו את מתח הסוללה ואת כיווני הצירים באופן עצמאי. נורית LED1 אמורה להחליף מצב כל חצי שנייה ו־LED2 אמורה לדלוק בחיבור. הבהוב מהיר של LED2 מציין כשל.

בדקו בפאנל את השם DRNTEST, את `versionFw`, את `info` ואת שינוי הנתונים בהטיה. לפני ניסוי עם עומס יש לאמת עם מכשיר מדידה את PB6 עד PB9, כולל כיבוי, ניתוק ופקיעת זמן. בדיקות התוכנה אינן אישור לטיסה.

## פרופילים ומפתחות

| ארגומנט של `build` | גרסה | יכולות |
| --- | --- | --- |
| `telemetry` | 1.1 | חיישנים, סוללה, RSSI ואבחון. TIM4 אינו מופעל |
| `bench` | 2.0 | גם כיול, תצוגת PID ובדיקת ערוץ בודד ללא מפתח |
| `remote` | 3.0 | גם תרגול, שלט רגיל וספורט, ייצוב, ייחוס אופק ודוח עצירה |
| `ota` | 3.1 | שתי בניות נפרדות A ו־B עם בקרה מלאה ועדכוני FCU1 |
| `all` | כל הגרסאות | כל חמשת קובצי היעד ובדיקות הקישור |

ב־V2 כל מי שמתחבר ב־Bluetooth יכול לשלוח פקודות מנוע ללא מפתח. בפרופיל ספורט יעד ההטיה הוא עד 22° קדימה ולצדדים ועד 23° אחורה. ברגיל היעד נשאר 15°. מפתח העדכון ב־`Firmware/Zephyr/private/ota.key` מיועד ללוח החדש בלבד. **שמרו גיבוי פרטי של מפתח העדכון ושל התקנת ה־SWD.** אם חסר מפתח ללוח קיים יש לשחזר את המקור. אין להחליף את הקבצים ב־`Bench/private`. אפשר להוסיף `private/mount.h` ייעודי לפי [הדוגמה](../Bench/mount.example.h) ולבנות מחדש עם `--pristine`.

רק בהקמה חדשה ללא מפתחות הריצו פעם אחת `.\Firmware\Zephyr\fcu.cmd init-keys`. הפקודה מסרבת לדרוס מפתחות. לבנייה ובדיקות מקומיות נוספות הריצו את הפקודות הבאות. שתי בדיקות ה־Python דורשות Developer PowerShell עם MSVC. בדיקת ה־OTA משתמשת גם ב־Node.js.

```powershell
.\Firmware\Zephyr\fcu.cmd build all
python -B Firmware/Bench/test/run.py
python -B Firmware/Zephyr/tests/test_ota.py
```

ממשק ה־BLE נשאר תואם ל[מפרט הפאנל](../../FCU-Panel/BLE.md). השרת הרגיל של `START_FCU.cmd` חותם על בקשות OTA במפתח של Bench. לבקר החדש אפשר להריץ מקומית את הפאנל הסטטי, לבחור בו את מפתח העדכון של Zephyr לפני החיבור ולבחור את חבילות העדכון בזמן הצורך. הגישו רק את תיקיית האתר. אין להגיש את תיקיות הקושחה או המפתחות.

```powershell
npm --prefix FCU-Panel run build
python -m http.server 8788 --bind 127.0.0.1 --directory FCU-Panel/build
```

[פתיחת הפאנל הסטטי המקומי](http://127.0.0.1:8788/)

## התקנה ראשונית עם OTA

לאחר בניית `ota` או `all` אפשר ליצור התקנה ראשונית אחת ללוח חדש. כל פקודות הבנייה והאריזה פועלות ללא מתכנת.

```powershell
.\Firmware\Zephyr\fcu.cmd package --version 1 --initial
```

ב־`out/ota/v1/` נוצרים קובץ התקנה אחד `install.hex`, שני קובצי גיבוי קוויים, שתי חבילות חתומות ורשימת SHA-256. קובץ ההתקנה ו־`wired_boot.bin` מכילים את מפתח העדכון. אין לשתף אותם או להעלות אותם ל־Git.

| אזור | כתובת | שימוש |
| --- | --- | --- |
| סקטור 0 | `0x08000000` | מנהל האתחול המקורי של FCU1 ומפתח עדכון |
| סקטורים 1 עד 3 | `0x08004000` | ללא נתונים בקובץ ההתקנה |
| סקטור 4 | `0x08010000` | Zephyr A עם אישור ההתקנה הראשונית |
| סקטור 5 | `0x08020000` | Zephyr B. בעת עדכון נמחק כל הסקטור של 128 KiB |

תקרת היישום היא `0xff00` בתים בכל אזור. לפני החתימה בלבד האריזה מציבה את מחסנית הכניסה ב־`0x20010000`, כנדרש ב־FCU1. מיד לאחר הכניסה `z_arm_reset` טוען את מחסנית Zephyr. אין שינוי בכתובות הקוד. מנהל האתחול הזעיר נשאר עצמאי כדי לאמת את היישום ולבחור גרסת גיבוי לפני עליית מערכת ההפעלה.

**רק להתקנה ראשונית אחרי גיבוי**, ודאו שאין גרסה קודמת ב־B. הריצו `.\Firmware\Zephyr\fcu.cmd flash initial` לצריבה ואימות של `install.hex` ולאחר מכן `.\Firmware\Zephyr\fcu.cmd debug A`. אין לצרוב ישירות את קובצי `zephyr.hex` או `zephyr.bin` של A או B. אין בהם חתימה או סימוני האתחול.

לעדכון עתידי בנו `build ota` ואז `package --version 2` עם מספר גדול מזה שמותקן. בחרו את `A.fcu` ו־`B.fcu` מתיקיית הגרסה החדשה בפאנל. נדרש אישור מאומת לגרסת ניסיון תוך שתי דקות. ראו [תהליך OTA ושחזור](../Bench/README.md#ota). בזמן ניסיון שעון ה־IWDG פעיל ועצירה בדיבאגר עלולה להביא לאיפוס וחזרה לגרסה קודמת.

## מבנה הקוד

- [app.overlay](app.overlay) משלים את הגדרת הלוח המובנית. [main.c](src/main.c) מנהל אתחול מוקדם, נעילת יציאות, טיימר Zephyr של מילישנייה ולולאת יישום שממתינה לסמפור.
- [bus.c](src/bus.c) מפעיל את SPI1 מול SPBTLE-RF ואת ADC1 בערוץ 9. החיישנים משתמשים בפיני SPI2 כ־GPIO למימוש SPI תלת־חוטי בתוכנה. כך אפשר לשחרר את קו הנתונים בין כתיבת הכתובת לקריאה ולשלוט במספר פעימות השעון גם בזמן פסיקה. [telemetry.c](src/telemetry.c) אחראי לרגיסטרים, ליחידות ולמסגרות.
- [transport.c](src/transport.c) ו־[radio.c](src/radio.c) מטפלים בתור HCI, בשירותי GATT ובפקודות. הפסיקה ב־PA4 מעירה את היישום. כל העברות ה־SPI נעשות מחוץ לפסיקה. מחסנית ה־BLE רצה במודול BlueNRG.
- [CMakeLists.txt](CMakeLists.txt) מקשר את קוד הבקרה, השלט, האימות ומקלט ה־OTA מ־[Bench](../Bench/). TIM4 נשאר במצב פולס בודד. כתיבת ה־Flash משתמשת ב־STM32 HAL של Zephyr. תצורת האתחול, ה־SysTick ולולאת ה־main הישנים אינם מקושרים.
