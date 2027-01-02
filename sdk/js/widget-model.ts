// The notebook owns the model. Both elements read its traits on the page
// thread, but only the view writes changes back to the kernel.
type Callback = (content?: unknown) => void;

export interface Model {
  get(name: string): unknown;
  on(event: string, cb: Callback): void;
  off(event?: string | null, cb?: Callback | null): void;
}

export interface ViewModel extends Model {
  set(name: string, value: unknown): void;
  save_changes(): void;
}

export function observe(model: Model, names: string[], update: () => void): () => void {
  const changes = names.map(name => `change:${name}`);
  for (const event of changes) model.on(event, update);
  return () => {
    for (const event of changes) model.off(event, update);
  };
}
