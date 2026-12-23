def setup
	$cache_x = Cache.new :filename =>"./foo.lmc"
	$cache_y = Cache.new :filename =>"./foo.lmc"
end

$assertions = {
	:success => 0,
	:failed => 0
}

setup

assert('set value') do
	assert_equal ($cache_x['test']='hello'), 'hello'
end

assert('get value') do
	assert_equal $cache_x['test'], $cache_y['test']
end

assert('get_by_no_lock value') do
	assert_equal $cache_x.get_by_no_lock('test'), $cache_y.get_by_no_lock('test')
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

Cache.drop :filename =>"./foo.lmc"

assert('insert data') do
  c = Cache.new :namespace => "inert_data_test"
  c.clear
  assert_equal 0, c.size

  1000.times do |i|
    c["#{i.to_s}_time"] = i.to_s
    assert_equal i.to_s, c["#{i.to_s}_time"]
  end

  1000.times { |i| assert_equal(i.to_s, c["#{i.to_s}_time"]) }

  assert_equal 1000, c.size
  c.clear

  # key <= 14 bytes
  1000.times do |i|
    c["#{i.to_s}_time_time"] = i.to_s
    assert_equal i.to_s, c["#{i.to_s}_time_time"]
  end
  1000.times { |i| assert_equal(i.to_s, c["#{i.to_s}_time_time"]) }
  assert_equal 1000, c.size
  c.clear

  # 17 bytes <= key <= 19 bytes
  1000.times do |i|
    key = "#{i.to_s}_time_time_time"
    c[key] = i.to_s
    assert_equal i.to_s, c[key]
    assert_equal i + 1, c.size
  end
  1000.times do |i|
    key = "#{i.to_s}_time_time_time"
    assert_equal i.to_s, c[key]
  end
  assert_equal 1000, c.size

  assert_equal nil, (Cache.drop :namespace => "inert_data_test")
end

assert('Cache#close') do
  3.times do
    c = Cache.new :namespace => "close_test", :size_mb => 1
    c["key"] = "value"
    c.close
    # every use of it raises, and another handle reads the same pool
    assert_raise(Cache::MemoryPoolClosed) { c["key"] }
    assert_raise(Cache::MemoryPoolClosed) { c.close }
    d = Cache.new :namespace => "close_test", :size_mb => 1
    assert_equal "value", d["key"]
    d.close
  end
  Cache.drop :namespace => "close_test"
end

# The names of each group have the same hash, so their entries share a bucket.
SAME_BUCKET = [["Aa", "BB"], ["AaAa", "AaBB", "BBAa", "BBBB"]]

assert('Cache#delete leaves the other keys') do
  Cache.drop :namespace => "delete_test"
  c = Cache.new :namespace => "delete_test", :size_mb => 1
  c["other"] = "value of other"
  free = c.shm_status[:free_bytes]

  SAME_BUCKET.each do |names|
    names.size.times do |first|
      # delete them one by one, from each of them on
      order = names[first..-1] + names[0, first]
      names.each { |name| c[name] = "value of #{name}" }
      assert_equal 1 + names.size, c.size

      order.each_with_index do |name, i|
        assert_true c.delete(name)
        assert_false c.delete(name)
        assert_nil c[name]
        order[(i + 1)..-1].each { |rest| assert_equal "value of #{rest}", c[rest] }
        assert_equal "value of other", c["other"]
        assert_equal names.size - i, c.size
      end
      # the memory of all of them is free again
      assert_equal free, c.shm_status[:free_bytes]
      assert_true c.check_consistency
    end
  end

  c.close
  Cache.drop :namespace => "delete_test"
end

assert('Cache#set in a pool that is full') do
  Cache.drop :namespace => "full_test"
  c = Cache.new :namespace => "full_test", :size_mb => 1
  c["count"] = "100"
  added = 0
  # big values first, and then small ones in what is left
  ["v" * 4000, "v" * 100, "v"].each do |value|
    begin
      loop do
        c["key#{added}"] = value
        added += 1
      end
    rescue Cache::MemoryPoolFull
    end
  end
  size = c.size
  free = c.shm_status[:free_bytes]
  assert_equal added + 1, size

  10.times do
    # an update that has no room leaves the value that the key has
    assert_raise(Cache::MemoryPoolFull) { c["count"] = "1" * 4000 }
    assert_equal "100", c["count"]
    # a new key that has no room leaves nothing, whether the value or the key is too long
    assert_raise(Cache::MemoryPoolFull) { c["new"] = "1" * 4000 }
    assert_raise(Cache::MemoryPoolFull) { c["new" * 2000] = "" }
    assert_nil c["new"]
  end
  assert_equal size, c.size
  assert_equal free, c.shm_status[:free_bytes]

  # room for a value, and not for its long key
  assert_true c.delete("key0")
  free = c.shm_status[:free_bytes]
  10.times do
    assert_raise(Cache::MemoryPoolFull) { c["new" * 2000] = "v" * 1000 }
  end
  assert_equal free, c.shm_status[:free_bytes]
  ["101", "102", "2" * 1000, "103"].each do |count|
    c["count"] = count
    assert_equal count, c["count"]
  end
  assert_true c.check_consistency

  c.close
  Cache.drop :namespace => "full_test"
end

assert('Cache.new and Cache.drop with a name that is not a String') do
  [1, 1.5, true, :pool, ["pool"]].each do |name|
    assert_raise(TypeError) { Cache.new :namespace => name, :size_mb => 1 }
    assert_raise(TypeError) { Cache.new :filename => name, :size_mb => 1 }
    assert_raise(TypeError) { Cache.drop :namespace => name }
    assert_raise(TypeError) { Cache.drop :filename => name }
  end
  assert_raise(TypeError) { Cache.new :namespace => "type_test", :size_mb => 1, :min_alloc_size => "1" }
  assert_raise(Cache::ArgError) { Cache.new :size_mb => 1 }
end

assert('Cache.new makes a file that only its user can open') do
  dir = PoolFiles.setup
  begin
    # nginx, for example, sets the umask to 0 when it becomes a daemon
    [0022, 0].each do |mask|
      old = PoolFiles.umask mask
      begin
        Cache.new(:namespace => "mode", :size_mb => 1).close
        assert_equal 0600, PoolFiles.mode("#{dir}/mode.lmc")
        Cache.new(:filename => "#{dir}/file", :size_mb => 1).close
        assert_equal 0600, PoolFiles.mode("#{dir}/file")
      ensure
        PoolFiles.umask old
      end
      Cache.drop :namespace => "mode"
      Cache.drop :filename => "#{dir}/file"
    end

    # a file of the version before, which all users could write to
    PoolFiles.write "#{dir}/mode.lmc", "", 0777
    Cache.new(:namespace => "mode", :size_mb => 1).close
    assert_equal 0600, PoolFiles.mode("#{dir}/mode.lmc")
    # the mode of a file that the script names is the choice of its owner
    PoolFiles.write "#{dir}/file", "", 0660
    Cache.new(:filename => "#{dir}/file", :size_mb => 1).close
    assert_equal 0660, PoolFiles.mode("#{dir}/file")
  ensure
    PoolFiles.reset
    ["mode.lmc", "file", ""].each { |name| PoolFiles.remove "#{dir}/#{name}" }
  end
end

assert('Cache.new :namespace opens only a file of its own') do
  dir = PoolFiles.setup
  text = "the text of another file\n"
  begin
    PoolFiles.write "#{dir}/other", text, 0600

    PoolFiles.symlink "#{dir}/other", "#{dir}/pool.lmc"
    assert_raise(Cache::ShmError) { Cache.new :namespace => "pool", :size_mb => 1 }
    PoolFiles.remove "#{dir}/pool.lmc"

    PoolFiles.symlink "#{dir}/none", "#{dir}/pool.lmc"
    assert_raise(Cache::ShmError) { Cache.new :namespace => "pool", :size_mb => 1 }
    assert_false PoolFiles.remove("#{dir}/none")
    PoolFiles.remove "#{dir}/pool.lmc"

    PoolFiles.link "#{dir}/other", "#{dir}/pool.lmc"
    assert_raise(Cache::ShmError) { Cache.new :namespace => "pool", :size_mb => 1 }
    PoolFiles.remove "#{dir}/pool.lmc"

    PoolFiles.mkdir "#{dir}/pool.lmc"
    assert_raise(Cache::ShmError) { Cache.new :namespace => "pool", :size_mb => 1 }
    PoolFiles.remove "#{dir}/pool.lmc"

    if PoolFiles.root?
      Cache.new(:namespace => "pool", :size_mb => 1).close
      PoolFiles.chown "#{dir}/pool.lmc", 12345
      assert_raise(Cache::ShmError) { Cache.new :namespace => "pool", :size_mb => 1 }
      PoolFiles.chown "#{dir}/pool.lmc", 0
      Cache.new(:namespace => "pool", :size_mb => 1).close
      Cache.drop :namespace => "pool"
    end

    assert_equal text, PoolFiles.read("#{dir}/other")

    # the pool can be made after that, and the link of a file that the script names is followed
    c = Cache.new :namespace => "pool", :size_mb => 1
    c["key"] = "value"
    PoolFiles.symlink "#{dir}/pool.lmc", "#{dir}/link"
    d = Cache.new :filename => "#{dir}/link", :size_mb => 1
    assert_equal "value", d["key"]
    d.close
    c.close
    PoolFiles.remove "#{dir}/pool.lmc"
    d = Cache.new :filename => "#{dir}/link", :size_mb => 1
    assert_nil d["key"]
    d.close
  ensure
    PoolFiles.reset
    ["pool.lmc", "link", "other", ""].each { |name| PoolFiles.remove "#{dir}/#{name}" }
  end
end

assert('the directory of the namespaces') do
  dir = PoolFiles.setup
  PoolFiles.reset
  begin
    old = PoolFiles.umask 0022
    begin
      assert_true PoolFiles.shared_directory?("#{dir}/new")
    ensure
      PoolFiles.umask old
    end
    assert_equal 01777, PoolFiles.mode("#{dir}/new")
    assert_true PoolFiles.shared_directory?("#{dir}/new")

    # a link of root or of this user is their choice, and one of another user is not used
    PoolFiles.symlink "#{dir}/new", "#{dir}/link"
    assert_true PoolFiles.shared_directory?("#{dir}/link")
    if PoolFiles.root?
      PoolFiles.chown "#{dir}/link", 12345
      assert_false PoolFiles.shared_directory?("#{dir}/link")
    end
    PoolFiles.write "#{dir}/file", "", 0600
    assert_false PoolFiles.shared_directory?("#{dir}/file")
  ensure
    ["new", "link", "file", ""].each { |name| PoolFiles.remove "#{dir}/#{name}" }
  end
end

# The tests from here on use a pool from several processes. A child sends back
# what its block returns, or the class of the exception that it raises.
def pool_child(uid = nil, &block)
  PoolFiles.start(uid) do
    begin
      block.call.inspect
    rescue => e
      e.class.inspect
    end
  end
end

# A directory for the pools of the block, which a user other than root can use as well
def with_pools(*names)
  dir = PoolFiles.setup
  begin
    yield dir
  ensure
    PoolFiles.reset
    names.each { |name| PoolFiles.remove "#{dir}/#{name}.lmc" }
    PoolFiles.remove dir
  end
end

def seconds
  start = PoolFiles.clock
  yield
  (PoolFiles.clock - start) / 1000.0
end

# A child process has the pool in the middle of an operation for ms milliseconds
def holding(name, ms)
  child = pool_child do
    held = PoolFiles.hold(name)
    PoolFiles.ready
    PoolFiles.sleep ms
    [held, PoolFiles.release]
  end
  yield
  # the pool was locked for this child until the end
  assert_equal "[true, true]", PoolFiles.result(child)
end

assert('Cache waits while another process uses the pool') do
  with_pools("wait") do
    c = Cache.new :namespace => "wait", :size_mb => 1
    c["key"] = "value"

    [0, 20].each do |alarm|
      begin
        PoolFiles.alarm alarm
        holding("wait", 300) { assert_equal "value", c["key"] }
        holding("wait", 300) { assert_equal "value", c.get("key") }
        holding("wait", 300) { c["key2"] = "value2" }
        holding("wait", 300) { assert_true c.delete("key2") }
      ensure
        PoolFiles.alarm 0
      end
      assert_nil c["key2"]
      assert_equal "value", c["key"]
    end
    c.close
  end
end

assert('Cache raises when it cannot get the pool') do
  with_pools("busy") do
    c = Cache.new :namespace => "busy", :size_mb => 1
    c["key"] = "value"
    # each of them waits for 2 seconds
    holding("busy", 7000) do
      assert_raise(Cache::LockTimedOut) { c["key"] }
      assert_raise(Cache::LockTimedOut) { c.delete "key" }
      assert_raise(Cache::LockTimedOut) { Cache.new :namespace => "busy", :size_mb => 1 }
    end
    assert_equal "value", c["key"]
    c.close
  end
end

assert('Cache.new for each use of a pool') do
  with_pools("each") do
    Cache.new(:namespace => "each", :size_mb => 1)["key"] = "value"
    # the GC frees the handles of the uses before
    took = seconds do
      100.times { assert_equal "value", Cache.new(:namespace => "each", :size_mb => 1)["key"] }
    end
    assert_true took < 2

    # and does not wait for the pool
    holding("each", 1000) { assert_true seconds { GC.start } < 0.5 }
    assert_equal "value", Cache.new(:namespace => "each", :size_mb => 1)["key"]
    GC.start
  end
end

assert('Cache after a process that ended in the middle of an operation') do
  with_pools("ended") do |dir|
    c = Cache.new :namespace => "ended", :size_mb => 1
    c["key"] = "value"

    # as the user of the workers of nginx, whose master process is root
    (PoolFiles.root? ? [nil, 12345] : [nil]).each do |uid|
      2.times do
        assert_equal "true", PoolFiles.result(pool_child { PoolFiles.hold("ended") })
        took = seconds do
          child = pool_child(uid) { [c["key"], c["key"], (c["other"] = "value2"), c["other"], c.delete("other")] }
          assert_equal '["value", "value", "value2", "value2", true]', PoolFiles.result(child)
        end
        assert_true took < 1
        assert_equal "value", c["key"]
        assert_equal 1, c.size
        assert_true c.check_consistency
      end
    end

    # a new handle, as of the next start of nginx
    assert_equal "true", PoolFiles.result(pool_child { PoolFiles.hold("ended") })
    took = seconds do
      d = Cache.new :namespace => "ended", :size_mb => 1
      assert_equal "value", d["key"]
      d.close
    end
    assert_true took < 1
    c.close
  end
end

assert('Cache after processes that ended anywhere in an operation') do
  with_pools("killed") do
    c = Cache.new :namespace => "killed", :size_mb => 1
    c["key"] = "value"
    free = c.shm_status[:free_bytes]
    names = (0..40).map { |i| "name#{i}" } + SAME_BUCKET[1]

    40.times do |round|
      children = (0..2).map do |i|
        pool_child do
          PoolFiles.ready
          n = round + i
          loop do
            name = names[n * 7 % names.size]
            n % 3 == 0 ? c.delete(name) : c[name] = "#{name}:" + "v" * (n * 13 % 200)
            n += 1
          end
        end
      end
      PoolFiles.sleep 5 + round % 7
      children.each { |child| PoolFiles.kill child }
      children.each { |child| assert_nil PoolFiles.result(child) }

      # each key has a whole value or none, and the number of the keys is right
      found = names.select { |name| c[name] }
      found.each do |name|
        value = c[name]
        assert_equal "#{name}:" + "v" * (value.size - name.size - 1), value
      end
      assert_equal "value", c["key"]
      assert_equal found.size + 1, c.size
      assert_true c.check_consistency
    end

    names.each { |name| c.delete name }
    assert_equal free, c.shm_status[:free_bytes]
    c.close
  end
end

assert('Cache.new with a :size_mb other than that of the pool') do
  with_pools("size") do
    c = Cache.new :namespace => "size", :size_mb => 4
    c["key"] = "value"
    total = c.shm_status[:total_bytes]

    [1, 2, 4, 8].each do |size|
      d = Cache.new :namespace => "size", :size_mb => size
      assert_equal "value", d["key"]
      assert_equal 1, d.size
      assert_equal "value", d.get_by_no_lock("key")
      # it uses all of the pool, which has the size that it was made with
      assert_equal total, d.shm_status[:total_bytes]
      12.times { |i| d["key#{i}"] = "#{i}" * 200000 }
      12.times { |i| assert_equal "#{i}" * 200000, c["key#{i}"] }
      assert_raise(Cache::MemoryPoolFull) { 12.times { |i| d["other#{i}"] = "v" * 200000 } }
      d.clear
      d["key"] = "value"
      assert_equal "value", c["key"]
      assert_true c.check_consistency
      d.close
    end
    c.close

    # as after the next start of nginx
    child = pool_child do
      d = Cache.new :namespace => "size", :size_mb => 1
      [d["key"], (d["key"] = "value2"), d.delete("key"), d.size]
    end
    assert_equal '["value", "value2", true, 0]', PoolFiles.result(child)
  end
end

assert('Cache#clear with a larger :size_mb than that of the pool') do
  with_pools("grow") do
    c = Cache.new :namespace => "grow", :size_mb => 1
    d = Cache.new :namespace => "grow", :size_mb => 3
    e = Cache.new :namespace => "grow", :size_mb => 1
    c["key"] = "value"
    d.clear
    assert_equal 3 * 1024 * 1024, d.shm_status[:total_bytes]
    8.times { |i| d["key#{i}"] = "#{i}" * 200000 }

    # the handles from before go on with the larger pool
    assert_equal 8, c.size
    assert_equal "0" * 200000, e.get_by_no_lock("key0")
    8.times { |i| assert_equal "#{i}" * 200000, c["key#{i}"] }
    c["key"] = "value"
    assert_equal "value", e["key"]
    c.clear
    assert_equal 3 * 1024 * 1024, e.shm_status[:total_bytes]
    assert_equal 0, d.size
    [c, d, e].each { |cache| cache.close }
  end
end

assert('Cache.new with a file that is not a whole pool') do
  with_pools("damaged") do |dir|
    path = "#{dir}/damaged.lmc"
    make = lambda do
      Cache.drop :namespace => "damaged"
      c = Cache.new :namespace => "damaged", :size_mb => 1
      c["key"] = "value"
      c.close
    end
    open_it = lambda { Cache.new :namespace => "damaged", :size_mb => 1 }

    # an empty file, and one that ends in the header, have no pool yet
    [0, 20].each do |size|
      make.call
      PoolFiles.patch path, size
      c = open_it.call
      assert_nil c["key"]
      c.close
    end

    make.call
    PoolFiles.patch path, 600000
    assert_raise(Cache::RecoveryFailed) { open_it.call }

    # the size of the pool and the place of its hashtable, which are out of it
    [[16, "\xff" * 8], [16, "\x01" + "\0" * 7], [32, "\xff" * 8], [32, "\x08" + "\0" * 7], [32, "\0\0\x0f\0\0\0\0\0"]].each do |offset, data|
      make.call
      PoolFiles.patch path, offset, data
      assert_raise(Cache::RecoveryFailed) { open_it.call }
    end

    make.call
    c = open_it.call
    assert_equal "value", c["key"]
    c.close
  end
end

assert('Cache.new and Cache.drop with a long name') do
  dir = PoolFiles.setup
  PoolFiles.reset
  begin
    # a path of up to 1022 bytes is used as it is
    path = "#{dir}/" + "./" * 500
    path = path[0, 1017] + "/pool"
    assert_equal 1022, path.size
    c = Cache.new :filename => path, :size_mb => 1
    c["key"] = "value"
    d = Cache.new :filename => "#{dir}/pool", :size_mb => 1
    assert_equal "value", d["key"]
    d.close
    c.close
    assert_nil Cache.drop(:filename => path)
    assert_false PoolFiles.remove("#{dir}/pool")

    # a longer one raises, also when "./" makes it longer
    ["#{path}l", "#{path}ll", path * 5, "p" * 1021, "p" * 1022, "p" * 5000].each do |name|
      assert_raise(Cache::ArgError) { Cache.new :filename => name, :size_mb => 1 }
      assert_raise(Cache::ArgError) { Cache.drop :filename => name }
    end
    # no file can have these names
    ["p" * 1020, "p" * 300].each do |name|
      assert_raise(Cache::ShmError) { Cache.new :filename => name, :size_mb => 1 }
      assert_nil Cache.drop(:filename => name)
    end
    assert_raise(Cache::ShmError) { Cache.new :namespace => "p" * 5000, :size_mb => 1 }
  ensure
    PoolFiles.remove "#{dir}/pool"
    PoolFiles.remove dir
  end
end
