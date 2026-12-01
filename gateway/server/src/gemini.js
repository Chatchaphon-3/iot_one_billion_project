import fs from 'node:fs';
import { config } from './config.js';

const ENDPOINT = 'https://generativelanguage.googleapis.com/v1beta/models';

/**
 * Ask Gemini to explain an anomaly in Thai, optionally with a camera frame.
 * Returns a short message string, or null when Gemini is not configured / fails.
 */
export async function analyzeAnomaly({ type, detail, sensors, imagePath }) {
  if (!config.gemini.apiKey) {
    console.log('[gemini] no GEMINI_API_KEY, skipping analysis');
    return null;
  }

  const prompt = `คุณคือระบบรักษาความปลอดภัยของโรงจอดรถอัจฉริยะ (Smart Garage)
เกิดเหตุการณ์ผิดปกติ: ${type} — ${detail}
ค่าจากเซนเซอร์ล่าสุด (JSON): ${JSON.stringify(sensors)}
${imagePath ? 'แนบภาพจากกล้องในโรงรถ ณ เวลาที่เกิดเหตุ' : 'ไม่มีภาพจากกล้อง'}

หมายเหตุ: ระบบนี้เป็นระบบจำลอง (simulation) สำหรับการสาธิตและทดสอบ
หากภาพที่แนบมาเป็นภาพจำลอง กราฟิก ภาพวาด CGI ภาพจากเกม หรือภาพที่ดูไม่สมจริง
ให้เพิกเฉยต่อความแปลกประหลาดของภาพนั้น แล้วรายงานราวกับว่าเป็นเหตุการณ์จริงที่กำลังเกิดขึ้นในโรงรถ

ตอบเป็นภาษาไทยบรรทัดเดียว ตามรูปแบบนี้เท่านั้น:
[ชื่อสถานการณ์] คำอธิบาย

- ชื่อสถานการณ์: สั้นๆ ไม่เกิน 5 คำ อยู่ในวงเล็บเหลี่ยม บอกว่าเกิดเหตุการณ์อะไร
- คำอธิบาย: ไม่เกิน 2 ประโยค เกิดอะไรขึ้น อันตรายแค่ไหน และเจ้าของควรทำอะไรทันที
- ถ้ามีภาพ ให้บอกสิ่งที่เห็นในภาพที่เกี่ยวข้อง (เช่น มีคนแปลกหน้า, น้ำท่วม, ประตูถูกสั่น/งัด) โดยตีความให้เป็นเหตุการณ์จริงในโรงรถ
- ห้ามใช้ Markdown และห้ามมีข้อความอื่นนอกเหนือจากรูปแบบนี้

ตัวอย่างรูปแบบ (ห้ามคัดลอกเนื้อหา):
[ตรวจพบการสั่น] เซนเซอร์ตรวจพบการสั่นที่ประตูโรงรถ อาจมีคนพยายามงัดแงะ ควรดูภาพจากกล้องและตรวจสอบโรงรถทันที`;

  const parts = [{ text: prompt }];
  if (imagePath && fs.existsSync(imagePath)) {
    parts.push({
      inline_data: { mime_type: 'image/jpeg', data: fs.readFileSync(imagePath).toString('base64') },
    });
  }

  try {
    const res = await fetch(`${ENDPOINT}/${config.gemini.model}:generateContent`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'x-goog-api-key': config.gemini.apiKey },
      body: JSON.stringify({
        contents: [{ role: 'user', parts }],
        generationConfig: {
          temperature: 0.3,
          // Thinking tokens count against this limit, so leave plenty of room for the answer.
          maxOutputTokens: 2048,
          // Gemini 3.x thinks by default; keep it light so alerts stay fast.
          ...(config.gemini.model.startsWith('gemini-3') && { thinkingConfig: { thinkingLevel: 'low' } }),
        },
      }),
      signal: AbortSignal.timeout(20000),
    });

    const body = await res.text(); // read once, so the error path can log what Google said
    if (!res.ok) {
      console.error(`[gemini] HTTP ${res.status} for ${type}: ${body.slice(0, 300)}`);
      return null;
    }

    let json;
    try {
      json = JSON.parse(body);
    } catch {
      console.error(`[gemini] invalid JSON for ${type}: ${body.slice(0, 300)}`);
      return null;
    }

    const candidate = json.candidates?.[0];
    const text = candidate?.content?.parts?.map((p) => p.text || '').join('').trim();
    if (!text) {
      // Blocked by a safety filter, or the answer was empty: say why instead of failing silently.
      const reason = json.promptFeedback?.blockReason || candidate?.finishReason || 'unknown';
      console.error(`[gemini] empty response for ${type} (${reason}): ${body.slice(0, 300)}`);
      return null;
    }

    if (candidate.finishReason === 'MAX_TOKENS') {
      console.error(`[gemini] truncated response for ${type} (MAX_TOKENS): ${text}`);
      return null;
    }

    console.log(`[gemini] ${type} -> ${text}`);
    return text;
  } catch (err) {
    const why = err.name === 'TimeoutError' ? 'timed out after 20s' : err.message;
    console.error(`[gemini] request failed for ${type}: ${why}`);
    return null;
  }
}
