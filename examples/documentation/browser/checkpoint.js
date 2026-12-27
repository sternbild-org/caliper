async function saveCheckpoint(controls) {
  const reply = await controls.runAction('save checkpoint');
  if (reply === null) return null;
  if (reply.status !== 'ok') {
    throw new Error(reply.error?.message ?? reply.error?.code ?? 'The checkpoint failed.');
  }
  return reply.message;
}
