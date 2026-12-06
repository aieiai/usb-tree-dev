'use strict';

/* ----------------------------------------------------------- CC 客户端 */

class CcAbortError extends Error {
  constructor(message = 'CC 传输已取消') {
    super(message);
    this.name = 'CcAbortError';
  }
}

/*
 * 单连接、单请求的 CC 客户端：响应按 cmd/subcmd 匹配，设备主动通知
 * （cmd=0x05）不参与匹配，直接交给 onNotification。
 */
class CcClient {
  constructor({ packetSize, write, log, onNotification }) {
    if (!Number.isInteger(packetSize) || packetSize < CC.MIN_FRAME_SIZE) {
      throw new Error(`CC 端点包大小无效：${packetSize}`);
    }
    this.packetSize = packetSize;
    this.write = write;
    this.log = log;
    this.onNotification = onNotification || null;
    this.responses = [];
    this.waiter = null;
    this.cancelled = false;
  }

  receive(data) {
    if (this.cancelled) return;
    const frame = parseRotGenFrame(data);
    if (!frame) {
      this.log(`忽略格式或 CRC 无效的响应：${toHex(data)}`, 'warn');
      return;
    }
    if ((frame.options & RG.OPT_REQUEST) !== 0) return;
    const msg = parseCcMessage(frame.payload);
    if (!msg) {
      this.log('忽略缺少 Rot-CC 头的响应', 'warn');
      return;
    }
    if (msg.cmd === CC.CMD_NOTIFY) {
      if (this.onNotification) {
        try {
          this.onNotification(msg);
        } catch (error) {
          this.log(`CC 通知处理失败：${error.message || error}`, 'err');
        }
      }
      return;
    }
    this.responses.push(msg);
    this.pump();
  }

  cancel() {
    if (this.cancelled) return;
    this.cancelled = true;
    this.settleWaiter(new CcAbortError());
  }

  settleWaiter(error, value) {
    const waiter = this.waiter;
    if (!waiter) return;
    clearTimeout(waiter.timer);
    this.waiter = null;
    if (error) waiter.reject(error);
    else waiter.resolve(value);
  }

  pump() {
    const waiter = this.waiter;
    if (!waiter) return;

    while (this.responses.length > 0) {
      const msg = this.responses.shift();
      if (msg.cmd !== waiter.cmd || msg.subcmd !== waiter.subcmd) {
        this.log(
          `忽略过期响应 cmd=0x${msg.cmd.toString(16)} ` +
          `subcmd=0x${msg.subcmd.toString(16)}`,
          'warn'
        );
        continue;
      }
      this.settleWaiter(null, msg);
      return;
    }
  }

  waitResponse(cmd, subcmd, timeoutMs, label) {
    if (this.cancelled) return Promise.reject(new CcAbortError());
    if (this.waiter) {
      return Promise.reject(new Error('CC 接收状态冲突：已有等待中的响应'));
    }

    return new Promise((resolve, reject) => {
      const waiter = { cmd, subcmd, label, resolve, reject, timer: 0 };
      this.waiter = waiter;
      waiter.timer = setTimeout(() => {
        if (this.waiter !== waiter) return;
        this.waiter = null;
        reject(new Error(`${label}超时（${timeoutMs / 1000} 秒）`));
      }, timeoutMs);
      this.pump();
    });
  }

  checkCancelled() {
    if (this.cancelled) throw new CcAbortError();
  }

  async request(cmd, subcmd, options = {}) {
    const {
      reserve = 0,
      payload = new Uint8Array(),
      label = `cmd=0x${cmd.toString(16)} subcmd=0x${subcmd.toString(16)}`,
      timeoutMs = 15000,
      retries = 10
    } = options;

    if (this.waiter) {
      throw new Error('CC 请求冲突：已有等待中的响应');
    }

    const frame = makeRotGenFrame(packCcMessage(cmd, subcmd, reserve, payload));
    if (frame.length > this.packetSize) {
      throw new Error(`${label} 帧长 ${frame.length} 超过端点 MPS ${this.packetSize}`);
    }

    /* 上一次请求超时后遗留的响应不应参与本次匹配。 */
    this.responses.length = 0;

    let lastError = null;
    for (let attempt = 1; attempt <= retries; attempt++) {
      this.checkCancelled();
      await this.write(frame, `${label}（第 ${attempt} 次）`);
      try {
        return await this.waitResponse(cmd, subcmd, timeoutMs, `${label}响应`);
      } catch (error) {
        if (this.cancelled || error instanceof CcAbortError) throw error;
        lastError = error;
        if (attempt < retries) {
          this.log(
            `${label} 失败，重试 ${attempt}/${retries}：` +
            `${error.message || error}`,
            'warn'
          );
        }
      }
    }
    throw lastError || new Error(`${label} 发送失败`);
  }

  async statusRequest(cmd, subcmd, options = {}) {
    const response = await this.request(cmd, subcmd, options);
    if (response.payload.length !== 4) {
      throw new Error(`${options.label || '请求'}响应长度异常`);
    }
    const status = readLe32(response.payload, 0);
    if (status !== 0) {
      throw new Error(
        `${options.label || '请求'}失败：${ccStatusText(status)}`
      );
    }
    return response;
  }

  async readPayload(cmd, subcmd, minLength, options = {}) {
    const response = await this.request(cmd, subcmd, options);
    if (response.payload.length >= minLength) {
      return response.payload;
    }
    if (response.payload.length === 4) {
      throw new Error(
        `${options.label || '请求'}失败：` +
        `${ccStatusText(readLe32(response.payload, 0))}`
      );
    }
    throw new Error(`${options.label || '请求'}响应长度异常`);
  }
}
