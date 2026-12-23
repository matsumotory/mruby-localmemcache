# mruby-localmemcache   [![Build Status](https://travis-ci.org/matsumotory/mruby-localmemcache.png?branch=master)](https://travis-ci.org/matsumotory/mruby-localmemcache)

it's based on [localmemcache](https://github.com/sck/localmemcache).

## Install

It's mrbgems.

When you use in your project, please add below to your ``build_config.rb``.

```ruby
  conf.gem :github => 'matsumoto-r/mruby-localmemcache'
```

## Test

```
rake test
```

## Description

```ruby
#Creates a new handle for accessing a shared memory region.

cache = Cache.new :namespace=>"foo", :size_mb=> 1
cache = Cache.new :namespace=>"foo", :size_mb=> 1, :min_alloc_size => 256
cache = Cache.new :filename=>"./foo.lmc"
cache = Cache.new :filename=>"./foo.lmc", :min_alloc_size => 512
```
You must supply at least a :namespace or :filename parameter
The size_mb defaults to 1024 (1 GB).


## Usage
- getter and setter

```ruby
cache["key"] = "value"
cache.set "key", "value"
cache["key"]    # => "value"
cache.get "key" # => "value"
```

see `test/cache.rb`

```ruby
$cache_x = Cache.new :filename =>"./foo.lmc"
$cache_y = Cache.new :filename =>"./foo.lmc"

assert('set value') do
  assert_equal ($cache_x['test']='hello'), 'hello'
end

assert('get value') do
  assert_equal $cache_x['test'], $cache_y['test']
end

assert('shm_status keys') do
  status = $cache_x.shm_status
  assert_equal status.keys.sort, [:free_bytes, :free_chunks, :largest_chunk, :total_bytes, :used_bytes]
end

assert('delete key') do
  assert_true $cache_x.delete('test')
  assert_false $cache_y.delete('test')
end

assert('fetch deleted key') do
  assert_nil $cache_x['test']
  assert_nil $cache_y['test']
end

$cache_x.close
$cache_y.close
Cache.drop :filename =>"./foo.lmc"
```

## The files of a pool

The pool of `:namespace=>"foo"` is in the file `foo.lmc` of
`/var/tmp/localmemcache`, or of the directory that the environment variable
`LMC_NAMESPACES_ROOT_PATH` names. `:filename` names the file itself.

`Cache.new` makes a new file with the mode 0600, so that only the user of the
process, and root, can open the pool. A process shares a pool with its child
processes, and with other processes of the same user.

All users of the machine can make files in `/var/tmp/localmemcache`. With
`:namespace`, `Cache.new` raises `Cache::ShmError` when the file is a symbolic
link, has more than one name, or is a file of another user who is not root, and
when `/var/tmp/localmemcache` itself is a symbolic link of such a user. Remove
the file, or the link, after a look at where it comes from. On a machine with other users, set
`LMC_NAMESPACES_ROOT_PATH` to a directory that only the user of the process can
write to: other users can still take a name in the shared directory first.

`Cache.new` opens the file of `:filename` as it is, whoever owns it, and
follows symbolic links to it.

A pool takes disk space only for what is in it. When the disk has no room for
more, `cache[key] = value` raises `Cache::MemoryPoolFull` on Linux, as it does
when the pool is full, and `Cache.new` raises `Cache::ShmError`.

`:size_mb` is the size of a new pool. A pool keeps the size that it was made
with: `Cache.new` with another `:size_mb` opens the whole pool as it is. To make
it larger, call `cache.clear` on a handle with the larger `:size_mb`, or remove
the pool with `Cache.drop`.

## Several processes

One process at a time reads or writes a pool, with a lock on its file (fcntl).
Another one waits, for 2 seconds at most, and then the method raises
`Cache::LockTimedOut`. The kernel releases the lock when a process ends. If that
was in the middle of a `set` or a `delete`, the next process that uses the pool
brings it into order first: the key has the value from before or the new one,
and the other keys keep their values. After a `clear`, the pool is empty.

Earlier versions of this gem locked a pool with a semaphore, so the two kinds do
not see each other's lock. Stop all processes that use a pool with an earlier
version before you start one with this version. The semaphores that are left
(`/dev/shm/sem.lmc-*` on Linux) have no use any more and can be removed.

## Contributing

Feel free to open tickets or send pull requests with improvements.
Thanks in advance for your help!

## License
under the MIT License:
- see [LICENSE file](/LICENSE)

