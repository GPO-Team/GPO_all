const purposeText = {
  verify_email: {
    subject: "GPO: подтверждение почты",
    body: link => `Чтобы завершить регистрацию в GPO, откройте ссылку:\n${link}\n\nСсылка действует 24 часа. Если вы не регистрировались, просто удалите это письмо.`,
  },
  reset_password: {
    subject: "GPO: восстановление пароля",
    body: link => `Чтобы задать новый пароль в GPO, откройте ссылку:\n${link}\n\nСсылка действует 1 час. Если вы не запрашивали восстановление, просто удалите это письмо.`,
  },
};

// Without SMTP the link is written to the service log so local development still works.
function createMailer({ config = {}, logger = console, createTransport } = {}) {
  const publicUrl = String(config.APP_PUBLIC_URL || "http://127.0.0.1:5173").replace(/\/$/, "");
  const linkFor = (purpose, token) =>
    `${publicUrl}/login?${purpose === "verify_email" ? "verify" : "token"}=${encodeURIComponent(token)}`;
  let transport = null;
  if (config.SMTP_HOST) {
    const factory = createTransport || require("nodemailer").createTransport;
    transport = factory({
      host: config.SMTP_HOST,
      port: config.SMTP_PORT,
      secure: config.SMTP_SECURE,
      auth: config.SMTP_USER ? { user: config.SMTP_USER, pass: config.SMTP_PASSWORD } : undefined,
    });
  }

  async function sendTokenLink({ to, purpose, token }) {
    const text = purposeText[purpose];
    if (!text) throw new Error(`Unknown mail purpose ${purpose}`);
    const link = linkFor(purpose, token);
    if (!transport) {
      logger.warn(JSON.stringify({ service: "mail", code: "smtp_not_configured", purpose, to, link }));
      return;
    }
    await transport.sendMail({ from: config.MAIL_FROM || config.SMTP_USER, to, subject: text.subject, text: text.body(link) });
  }

  return { configured: Boolean(transport), sendTokenLink, close: () => transport?.close?.() };
}

module.exports = { createMailer };
