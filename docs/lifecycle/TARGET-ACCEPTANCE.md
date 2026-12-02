# ตรวจรับ AI Usage Display และ firmware

ใช้กับ `app-role-08` เมื่อส่งมอบ backend, relay หรือ ESP32-2432S028 และเมื่อเปลี่ยน quota provider หรือรุ่น firmware

| ผู้รับผิดชอบ | การกระทำ | หลักฐานที่ส่งต่อ |
|---|---|---|
| เจ้าของบัญชี quota | อนุมัติ provider, plan และ host ที่อ่าน quota ได้ ตรวจสิทธิ์จากบัญชีทดสอบ | ชื่อ provider/status และช่วง quota โดยเก็บค่าบัญชีในระบบที่ได้รับอนุญาต |
| ผู้ดูแล backend และ relay | เทียบ revision, `/health`, `/ready`, สถานะของ snapshot และผลเมื่อหมดอายุ | revision, สถานะ HTTP, จำนวน provider และผลการฟื้นตัวหลัง push |
| ผู้เตรียม firmware | คอมไพล์โปรไฟล์บอร์ดที่กำหนด ตรวจ version, ขนาด และ SHA-256 ของ artifact จาก toolchain ที่ตรึง | รุ่น core/library และตัวระบุไฟล์สำหรับเทียบกับ manifest |
| ผู้ทดสอบอุปกรณ์ | ทดสอบบน ESP32-2432S028 ที่ได้รับอนุญาต สลับออนไลน์/ออฟไลน์ ตรวจ LIVE/STALE และผลหลังเปิดใหม่ | ชนิดบอร์ด รุ่นก่อน/หลัง รูปหน้าจอหรือผลทดสอบที่เปิดเผยได้ |
| ผู้รับมอบ | ตรวจความตรงกันของ backend, manifest และที่แสดงบนบอร์ดก่อนตัดสินใจ | มติ release เกณฑ์พักและวิธีกลับรุ่นที่อนุมัติ |

## ขั้นตรวจในเครื่อง

1. จาก `backend` รัน `npm ci`, `npm run typecheck`, `npm test` และ `npm run build` ใช้ `npm run smoke:recovery` กับ host fixture ที่มี snapshot สดครบตามขอบเขต
2. เมื่อมี Arduino CLI 1.5.1, ESP32 core 3.3.11 และ libraries ตาม [คู่มือบอร์ด](../firmware-upload.md) ให้ติดตั้ง `User_Setup.h` ตามคู่มือ แล้วรัน `bash firmware/scripts/release-ota.sh --build` จาก root เครื่องหมาย `--build` ใช้สร้างไฟล์ในเครื่องเพื่อทวนขนาดและ SHA-256
3. ให้ host และ relay ทดสอบใช้ loopback กับ snapshot ที่สร้างขึ้น ทวน `/ready` ก่อน push, การอ่าน `GET /api/ai-usage` ด้วย device token, reset time และสถานะของ provider หลังหมดอายุ relay ควรตอบ `503` จน host ส่ง snapshot ใหม่
4. ให้ relay ทดสอบรับ binary ที่สร้างขึ้น ตรวจชื่อรุ่น ขนาด และ MD5 ใน manifest เทียบกับ bytes ที่ดาวน์โหลด ตรวจ SHA-256 เพิ่มเพื่อผูกไฟล์กับใบ build เปิดดูค่าที่แสดงเป็น `stale` เมื่อ snapshot ของ provider เก่าและยังมีช่วงเดิม

## ขั้นรับมอบบนบอร์ดและเงื่อนไขพัก

1. เจ้าของยืนยันบัญชี quota และ relay เป้าหมาย ใช้เฉพาะ device token กับบอร์ด ตรวจชื่อบอร์ด พอร์ต และเวอร์ชันที่ติดตั้งก่อนเริ่ม
2. ใช้ USB เมื่อบอร์ดชี้ไปที่ HTTP LAN ส่วน OTA ให้ทดสอบผ่าน HTTPS relay ที่ตรวจ certificate ได้ ใช้รุ่นที่ใหม่กว่ารุ่นในบอร์ดตาม [คู่มือ OTA และ relay](../hosted-relay.md)
3. บันทึกผล 5H/WK, reset time, LIVE/STALE, ค่าเมื่อ offline และการ refresh หลังกลับออนไลน์ จากนั้นเทียบรุ่นหลัง reboot กับ manifest ที่ได้รับอนุญาต
4. พักเมื่อ quota มีที่มาไม่ชัด รุ่นหลัง reboot ต่างจาก manifest, ขนาดหรือ digest ต่างจากไฟล์ที่อนุมัติ หรือบอร์ดเปิดไม่ครบ ให้เก็บ manifest และตัวบ่งชี้สถานะก่อนให้เจ้าของเลือกรุ่น USB ที่ผ่านการตรวจหรือ rollback ที่อนุมัติ

## ผลที่ทวนแล้ว

สร้าง ESP32 binary จริงสำหรับ `esp32:esp32:esp32` จากสคริปต์ `--build` หลังแก้ให้คัดลอก `ota_transport.h` ครบ ทวนด้วย Node build จริงสองตัวที่ต่อกันบน loopback และ snapshots สังเคราะห์ 5 provider ทดสอบ snapshot หมดอายุ การ push รอบใหม่ และดาวน์โหลด binary ตรงกับ manifest แล้ว การตรวจบนจอ ESP32 และการอัปเดตผ่าน HTTPS relay เป้าหมายยังต้องใช้บอร์ดและบัญชีที่ได้รับอนุญาต

[ขั้นงานรายบทบาท](APPLICATION-ROLE-ACTIONS.md) · [ขอบเขตการเข้าถึง](../security.md)
