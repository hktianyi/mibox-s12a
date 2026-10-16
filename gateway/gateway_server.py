#!/usr/bin/env python3
"""
Xiaomi AI Speaker (S12A) - Google Gemini Live Edge Relay Gateway
Maintains persistent WebSocket session with Google Gemini Live API,
relays full-duplex VoIP audio, computes RMS audio energy for silence detection,
gates upstream audio during playback to completely eliminate self-interruption (False Barge-in),
logs user and model speech transcripts, and handles voice exit.
"""

import os
import sys
import yaml
import asyncio
import struct
import math
import logging
from typing import Optional
from google import genai
from google.genai import types
import opuslib

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
    datefmt="%H:%M:%S"
)
logger = logging.getLogger("GeminiRelay")

# Protocol Constants
MAGIC = b"GM"
MSG_AUDIO_UPSTREAM   = 0x01 # Soundbox -> VPS (16kHz S16_LE PCM or Opus frame)
MSG_AUDIO_DOWNSTREAM = 0x02 # VPS -> Soundbox (24kHz S16_LE PCM chunk)
MSG_INTERRUPT        = 0x03 # VPS -> Soundbox (Barge-in / cancel playback)
MSG_START_SESSION    = 0x04 # Soundbox -> VPS (Wakeup trigger)
MSG_SESSION_READY    = 0x05 # VPS -> Soundbox (Gemini ready)
MSG_SESSION_TIMEOUT  = 0x06 # VPS -> Soundbox (8s silence timeout / voice exit)
MSG_STOP_SESSION     = 0x07 # Soundbox -> VPS (User exit)
MSG_PING             = 0x08
MSG_PONG             = 0x09
MSG_SYNC_CONFIG      = 0x0A

EXIT_KEYWORDS = [
    "结束对话"
]


def parse_varint(data: bytes, offset: int):
    res = 0
    shift = 0
    while offset < len(data):
        b = data[offset]
        offset += 1
        res |= (b & 0x7F) << shift
        if not (b & 0x80):
            break
        shift += 7
    return res, offset

def extract_opus_from_protobuf(data: bytes) -> Optional[bytes]:
    """Extract Opus bytes from Xiaomi speech_message Protobuf packet."""
    try:
        offset = 0
        while offset < len(data):
            tag, offset = parse_varint(data, offset)
            wire_type = tag & 0x07
            field_num = tag >> 3
            if wire_type == 0:
                _, offset = parse_varint(data, offset)
            elif wire_type == 2:
                length, offset = parse_varint(data, offset)
                field_data = data[offset:offset+length]
                offset += length
                if field_num == 2: # upward
                    sub_offset = 0
                    while sub_offset < len(field_data):
                        sub_tag, sub_offset = parse_varint(field_data, sub_offset)
                        sub_wire = sub_tag & 0x07
                        sub_field = sub_tag >> 3
                        if sub_wire == 0:
                            _, sub_offset = parse_varint(field_data, sub_offset)
                        elif sub_wire == 2:
                            sub_len, sub_offset = parse_varint(field_data, sub_offset)
                            st_data = field_data[sub_offset:sub_offset+sub_len]
                            sub_offset += sub_len
                            if sub_field == 4: # stream_transmitting
                                st_offset = 0
                                while st_offset < len(st_data):
                                    st_tag, st_offset = parse_varint(st_data, st_offset)
                                    st_w = st_tag & 0x07
                                    st_f = st_tag >> 3
                                    if st_w == 0:
                                        _, st_offset = parse_varint(st_data, st_offset)
                                    elif st_w == 2:
                                        s_len, st_offset = parse_varint(st_data, st_offset)
                                        opus_bytes = st_data[st_offset:st_offset+s_len]
                                        st_offset += s_len
                                        if st_f == 2: # stream
                                            return opus_bytes
    except Exception as e:
        logger.debug(f"Failed to extract Opus from proto: {e}")
    return data

def calculate_pcm_rms(pcm_data: bytes) -> float:
    """Calculate Root Mean Square (RMS) energy for 16-bit signed PCM samples."""
    if not pcm_data or len(pcm_data) < 2:
        return 0.0
    count = len(pcm_data) // 2
    try:
        samples = struct.unpack(f"<{count}h", pcm_data[:count*2])
        sum_sq = sum(s * s for s in samples)
        return math.sqrt(sum_sq / count)
    except Exception:
        return 0.0

class GeminiLiveRelayServer:
    def __init__(self, config_path: str):
        with open(config_path, "r", encoding="utf-8") as f:
            self.cfg = yaml.safe_load(f)

        self.api_key = os.environ.get("GEMINI_API_KEY") or self.cfg["gemini"].get("api_key")
        self.model_name = self.cfg["gemini"].get("model", "gemini-3.8-live-extended-thinking")
        self.voice_name = self.cfg["gemini"].get("voice", "Kore")
        self.thinking_level = self.cfg["gemini"].get("thinking_level", "low")
        self.silence_timeout = self.cfg["gemini"].get("silence_timeout_seconds", 10)
        self.silence_threshold_rms = self.cfg["gemini"].get("silence_rms_threshold", 600)
        self.barge_in_rms_threshold = self.cfg["gemini"].get("barge_in_rms_threshold", 2500)
        self.system_instruction = self.cfg["gemini"].get("system_instruction", "")
        self.exit_keywords = [k.lower() for k in self.cfg["gemini"].get("exit_keywords", EXIT_KEYWORDS)]
        self.trigger_keywords = self.cfg["gemini"].get("trigger_keywords", ["启动双子座", "开启双子座", "召唤双子座"])
        self.host = self.cfg["server"].get("host", "0.0.0.0")
        self.port = self.cfg["server"].get("port", 9876)

        self.opus_decoder = opuslib.Decoder(16000, 1)
        self.client = genai.Client(api_key=self.api_key, http_options={"api_version": "v1beta"})
        
        self.active_session = None
        self.client_writer: Optional[asyncio.StreamWriter] = None
        self.receive_task: Optional[asyncio.Task] = None
        self.timeout_timer_task: Optional[asyncio.Task] = None
        self.is_gemini_speaking = False
        self.is_greeting = False
        self.session_active = False
        self.exit_after_turn = False
        self._audio_frames_in = 0
        self._startup_discard_frames = 0

    def resolve_model_name(self) -> str:
        """Resolve model name, supporting 'auto' and 'latest' aliases."""
        alias = self.model_name.lower().strip()
        if alias in ["auto", "latest", "gemini-live-latest"]:
            # Auto-priority: current production champion gemini-3.8-live, then permanent floating alias
            return "gemini-3.8-live"
        return self.model_name

    def build_live_config(self, model_name: str) -> types.LiveConnectConfig:
        speech_cfg = types.SpeechConfig(
            voice_config=types.VoiceConfig(
                prebuilt_voice_config=types.PrebuiltVoiceConfig(voice_name=self.voice_name)
            )
        )
        kwargs = {
            "response_modalities": ["AUDIO"],
            "speech_config": speech_cfg,
            "input_audio_transcription": types.AudioTranscriptionConfig(language_codes=["zh-CN"]),
            "output_audio_transcription": types.AudioTranscriptionConfig(language_codes=["zh-CN"]),
        }
        if self.system_instruction:
            kwargs["system_instruction"] = types.Content(
                parts=[types.Part.from_text(text=self.system_instruction)]
            )
        if "extended-thinking" in model_name:
            kwargs["thinking_config"] = types.ThinkingConfig(thinking_level=self.thinking_level)

        return types.LiveConnectConfig(**kwargs)


    async def send_packet(self, writer: asyncio.StreamWriter, msg_type: int, payload: bytes = b""):
        try:
            hdr = MAGIC + struct.pack("!BI", msg_type, len(payload))
            writer.write(hdr + payload)
            await writer.drain()
        except Exception as e:
            logger.warning(f"Failed to send packet {msg_type}: {e}")

    def reset_silence_timer(self):
        """Reset the silence timeout countdown."""
        if self.timeout_timer_task and not self.timeout_timer_task.done():
            self.timeout_timer_task.cancel()
        
        async def timer_coro():
            try:
                await asyncio.sleep(self.silence_timeout)
                logger.info(f"Silence timeout ({self.silence_timeout}s) expired with no user speech. Exiting Gemini session.")
                if self.client_writer:
                    await self.send_packet(self.client_writer, MSG_SESSION_TIMEOUT)
                self.session_active = False
            except asyncio.CancelledError:
                pass

        self.timeout_timer_task = asyncio.create_task(timer_coro())

    async def handle_gemini_downlink(self, session, writer: asyncio.StreamWriter):
        """Receive audio streams, transcripts, and status updates from Gemini."""
        logger.info("Started Gemini downlink receiver task.")
        turn_audio_bytes = 0
        try:
            while self.session_active:
                async for response in session.receive():
                    if not self.session_active:
                        break
                    sc = response.server_content
                    if sc is None:
                        continue

                    # 1. User Speech Transcription & Voice Exit Detection
                    if sc.input_transcription and getattr(sc.input_transcription, "text", None):
                        user_text = sc.input_transcription.text.strip()
                        if user_text:
                            logger.info(f"🗣️  [User]: {user_text}")
                            user_text_lower = user_text.lower()
                            for kw in self.exit_keywords:
                                if kw in user_text_lower:
                                    logger.info(f"Exit keyword '{kw}' detected in user speech. Will terminate session after turn.")
                                    self.exit_after_turn = True
                                    break

                    # 2. Gemini Speech Transcription
                    if sc.output_transcription and getattr(sc.output_transcription, "text", None):
                        gemini_text = sc.output_transcription.text.strip()
                        if gemini_text:
                            logger.info(f"🤖 [Gemini]: {gemini_text}")

                    # 3. Handle Barge-in interruption
                    if getattr(sc, "interrupted", False):
                        if self.is_greeting:
                            logger.info("Ignoring interrupt signal during initial proactive greeting.")
                        elif self.is_gemini_speaking:
                            logger.info(">>> Gemini interrupted by user speech! Silencing speaker.")
                            self.is_gemini_speaking = False
                            turn_audio_bytes = 0
                            await self.send_packet(writer, MSG_INTERRUPT)
                            self.reset_silence_timer()
                        continue

                    # 4. Handle audio and text streams
                    if sc.model_turn is not None:
                        if not self.is_gemini_speaking:
                            self.is_gemini_speaking = True
                            # Cancel silence timer while Gemini is speaking
                            if self.timeout_timer_task and not self.timeout_timer_task.done():
                                self.timeout_timer_task.cancel()

                        for part in sc.model_turn.parts:
                            if part.text:
                                logger.info(f"🤖 [Gemini Thought/Text]: {part.text.strip()}")
                            if part.inline_data and part.inline_data.data:
                                pcm_chunk = part.inline_data.data
                                turn_audio_bytes += len(pcm_chunk)
                                await self.send_packet(writer, MSG_AUDIO_DOWNSTREAM, pcm_chunk)

                    # 5. Handle end of Gemini turn
                    if getattr(sc, "turn_complete", False):
                        logger.info("Gemini finished speaking turn.")
                        self.is_gemini_speaking = False
                        self.is_greeting = False

                        if self.exit_after_turn:
                            wait_sec = (turn_audio_bytes / 48000.0) + 0.3
                            logger.info(f"User requested exit. Waiting {wait_sec:.2f}s for farewell audio ({turn_audio_bytes} bytes) to finish playback...")
                            await asyncio.sleep(wait_sec)
                            logger.info("Terminating session gracefully.")
                            await self.send_packet(writer, MSG_SESSION_TIMEOUT)
                            self.session_active = False
                            break
                        else:
                            turn_audio_bytes = 0
                            self.reset_silence_timer()

        except asyncio.CancelledError:
            logger.info("Gemini downlink receiver task cancelled.")
        except Exception as e:
            logger.error(f"Error in Gemini downlink loop: {e}", exc_info=True)

    async def handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter):
        peer = writer.get_extra_info("peername")
        logger.info(f"Soundbox client connected from {peer}")
        self.client_writer = writer

        live_session_cm = None
        live_session = None

        try:
            while True:
                # Read 7-byte header: MAGIC(2) + TYPE(1) + LEN(4)
                hdr = await reader.readexactly(7)
                if hdr[:2] != MAGIC:
                    logger.warning(f"Invalid magic header: {hdr[:2]}")
                    break
                msg_type, payload_len = struct.unpack("!BI", hdr[2:])
                payload = await reader.readexactly(payload_len) if payload_len > 0 else b""

                # 1. Start Session Request
                if msg_type == MSG_START_SESSION:
                    target_model = self.resolve_model_name()
                    logger.info(f"Received MSG_START_SESSION from soundbox. Connecting to model: {target_model} (configured: {self.model_name}, voice: {self.voice_name})")
                    self.session_active = True
                    self.is_gemini_speaking = False
                    self.is_greeting = True
                    self.exit_after_turn = False
                    self._audio_frames_in = 0
                    # Discard first 10 frames (~400ms) to eliminate XiaoAi's wake-up audio remnant
                    self._startup_discard_frames = 10

                    if self.receive_task and not self.receive_task.done():
                        self.receive_task.cancel()

                    live_config = self.build_live_config(target_model)
                    try:
                        live_session_cm = self.client.aio.live.connect(model=target_model, config=live_config)
                        live_session = await live_session_cm.__aenter__()
                    except Exception as ce:
                        err_str = str(ce)
                        if ("1008" in err_str or "not found" in err_str or "not supported" in err_str) and target_model != "gemini-2.5-flash-native-audio-latest":
                            fallback_model = "gemini-2.5-flash-native-audio-latest"
                            logger.warning(f"⚠️ Model '{target_model}' unavailable ({ce}). Automatically falling back to official floating alias: {fallback_model}")
                            live_config = self.build_live_config(fallback_model)
                            live_session_cm = self.client.aio.live.connect(model=fallback_model, config=live_config)
                            live_session = await live_session_cm.__aenter__()
                        else:
                            raise

                    self.active_session = live_session

                    # Start downlink receiver task
                    self.receive_task = asyncio.create_task(self.handle_gemini_downlink(live_session, writer))
                    await self.send_packet(writer, MSG_SESSION_READY)

                    # Send proactive greeting so Gemini speaks immediately upon wake-up
                    logger.info("Sending proactive greeting prompt to Gemini Live...")
                    try:
                        await live_session.send_client_content(
                            turns=[
                                types.Content(
                                    role="user",
                                    parts=[
                                        types.Part.from_text(
                                            text="用户唤醒了你。请用一句简短温和的话（如：你好！我是双子座，请问有什么可以帮你的？）打招呼，表明你已在线。"
                                        )
                                    ]
                                )
                            ],
                            turn_complete=True
                        )
                    except Exception as ge:
                        logger.error(f"Failed to send proactive greeting: {ge}")

                # 2. Audio Upstream
                elif msg_type == MSG_AUDIO_UPSTREAM:
                    if self.session_active and live_session:
                        pcm_16k = None
                        if len(payload) >= 320 and len(payload) % 2 == 0:
                            pcm_16k = payload
                        else:
                            opus_frame = extract_opus_from_protobuf(payload)
                            if opus_frame:
                                try:
                                    pcm_16k = self.opus_decoder.decode(opus_frame, 320)
                                except Exception as de:
                                    logger.warning(f"Opus decode error: {de}")

                        if pcm_16k:
                            # Calculate audio energy (RMS)
                            rms = calculate_pcm_rms(pcm_16k)

                            # Discard startup frames (XiaoAi wake-up audio remnant) or gate during initial proactive greeting
                            if self._startup_discard_frames > 0 or self.is_greeting:
                                if self._startup_discard_frames > 0:
                                    self._startup_discard_frames -= 1
                                pcm_to_send = b"\x00" * len(pcm_16k)
                            elif self.is_gemini_speaking:
                                # While Gemini is speaking:
                                # If energy is below barge_in_rms_threshold, it is acoustic leakage / echo from speaker.
                                # Stream digital zero (silence) to Gemini Live so Gemini will NEVER self-interrupt or abort!
                                if rms < self.barge_in_rms_threshold:
                                    pcm_to_send = b"\x00" * len(pcm_16k)
                                else:
                                    # User is speaking loudly to interrupt Gemini!
                                    logger.info(f"User speaking during playback (Barge-in attempt, RMS: {rms:.1f} >= {self.barge_in_rms_threshold})")
                                    pcm_to_send = pcm_16k
                            else:
                                # Gemini is waiting for user speech
                                pcm_to_send = pcm_16k
                                if rms > self.silence_threshold_rms:
                                    self.reset_silence_timer()

                            try:
                                await live_session.send_realtime_input(
                                    audio={"data": pcm_to_send, "mime_type": "audio/pcm;rate=16000"}
                                )
                                self._audio_frames_in += 1
                                if self._audio_frames_in == 1 or self._audio_frames_in % 100 == 0:
                                    logger.info(f"Relayed audio frames (count: {self._audio_frames_in}, len: {len(pcm_to_send)}, rms: {rms:.1f})")
                            except Exception as e:
                                logger.warning(f"GenAI send error (frame {self._audio_frames_in}): {e}")

                # 3. Stop Session Request
                elif msg_type == MSG_STOP_SESSION:
                    logger.info("Received MSG_STOP_SESSION from soundbox.")
                    self.session_active = False
                    if self.timeout_timer_task and not self.timeout_timer_task.done():
                        self.timeout_timer_task.cancel()
                    break

                # 4. Heartbeat Ping
                elif msg_type == MSG_PING:
                    await self.send_packet(writer, MSG_PONG)

        except asyncio.IncompleteReadError:
            logger.info("Soundbox client disconnected.")
        except Exception as e:
            logger.error(f"Error handling soundbox client: {e}", exc_info=True)
        finally:
            self.session_active = False
            if self.timeout_timer_task and not self.timeout_timer_task.done():
                self.timeout_timer_task.cancel()
            if self.receive_task and not self.receive_task.done():
                self.receive_task.cancel()
            if live_session_cm:
                try:
                    await live_session_cm.__aexit__(None, None, None)
                except Exception:
                    pass
            writer.close()
            await writer.wait_closed()
            self.client_writer = None
            logger.info("Soundbox connection closed and resources released.")

    async def run(self):
        server = await asyncio.start_server(self.handle_client, self.host, self.port)
        addr = server.sockets[0].getsockname()
        logger.info(f"Gemini Live Edge Relay Gateway listening on {addr}")
        async with server:
            await server.serve_forever()

if __name__ == "__main__":
    config_file = sys.argv[1] if len(sys.argv) > 1 else "/root/work/agy-rea-mibox/gateway/config.yaml"
    relay = GeminiLiveRelayServer(config_file)
    asyncio.run(relay.run())
