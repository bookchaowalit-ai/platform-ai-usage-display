# ขั้นส่งต่องานรายบทบาทของ platform-ai-usage-display

ทบทวนจากซอร์ส `37c2cc268418` วันที่ 2 ธันวาคม 2026

| บทบาท | จุดเริ่มและสิ่งที่ทำ | ผลที่ส่งต่อ |
|---|---|---|
| เจ้าของงาน | เลือก provider summary และหน้าจอของเครื่องที่จะทดสอบด้วยข้อมูลจำลอง | ขอบเขต ผู้รับผล และข้อที่ต้องให้เจ้าของตัดสิน |
| ผู้ปฏิบัติงาน | เมื่อขอบเขตและ input พร้อม ให้ ใช้ snapshot fixture ตรวจ UsageService, relay และการแสดง stale/error บนจอ | ผล candidate หรือรายการที่ยังทวนไม่ได้พร้อม revision |
| ผู้ตรวจ | เมื่อได้รับ candidate ให้ เทียบ backend timestamp กับข้อมูลที่ ESP32 แสดงตาม fixture และทวนขอบเขต relay | หลักฐาน expected/observed และข้อผิดพลาดที่ต้องส่งกลับ |
| ผู้รับช่วง | เมื่อทราบผลตรวจ ให้ ส่งรุ่น backend/firmware กับผล fresh, stale และ error ให้เจ้าของอุปกรณ์ | บันทึกรับมอบหรือรายการที่ยังต้องให้ owner ตัดสิน |

## เงื่อนไขพักและการส่งต่อข้อยกเว้น

คง snapshot เดิมเมื่อข้อมูลใหม่ไม่ครบ และพักการอัปเดตอุปกรณ์ถ้าไม่มีผลตรวจ เก็บเหตุที่พัก, ขอบเขตที่ตรวจแล้ว, revision และผู้รับผิดชอบก่อนทำต่อ

หลักฐานที่ใช้ได้ระบุ scope และ source อ้างอิง ให้ยืนยันสิทธิ์ก่อนส่ง artifact หรือผลจาก target ให้ผู้รับอื่น

อ้างอิง [01-business-process.md](../diagrams/01-business-process.md) · [PRODUCT.md](../../PRODUCT.md) · [usage-service.ts](../../backend/src/lib/usage-service.ts) · [relay-push.mjs](../../backend/scripts/relay-push.mjs) · [esp32-lvgl.ino](../../firmware/esp32-lvgl/esp32-lvgl.ino) · [hosted-relay.md](../hosted-relay.md)
